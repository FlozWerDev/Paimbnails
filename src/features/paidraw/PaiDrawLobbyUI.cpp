#include "PaiDrawUI.hpp"
#include "PaiDrawManager.hpp"
#include "PaiDrawSharedUI.hpp"

#include "../../framework/EventBus.hpp"
#include "../../utils/DynamicPopupRegistry.hpp"
#include "../../utils/GeodeTextInputSafe.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/PaimonNotification.hpp"
#include "../achievements/services/AchievementService.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/loader/Loader.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/string.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paidraw {

namespace {

namespace ui = paimon::ui;
using paimon::loc::tx;
using namespace paidraw::ui_shared;

void updateButtonTextInPlace(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin, float innerWidth = 96.f) {
    if (!item) return;
    float const baseScale = item->m_baseScale > 0.f ? item->m_baseScale : 0.7f;
    ui::setButtonSkin(item, skin);
    if (auto* btnSpr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        btnSpr->setString(text);
        if (btnSpr->m_label) {
            btnSpr->m_label->limitLabelWidth(innerWidth, btnSpr->m_scale, 0.1f);
        }
        btnSpr->updateBGImage(ui::buttonTexture(skin));
    }
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

class PaiDrawPasswordPopup : public PaimonPopup {
public:
    static PaiDrawPasswordPopup* create(uint32_t roomId, std::string code = "") {
        auto* ret = new PaiDrawPasswordPopup();
        if (ret && ret->init(roomId, std::move(code))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    void onClose(CCObject* sender) override {
        paimon::ui::detachGeodeTextInputsRecursive(this);
        m_passInput = nullptr;
        PaimonPopup::onClose(sender);
    }

protected:
    bool init(uint32_t roomId, std::string code) {
        if (!PaimonPopup::init(280.f, 150.f)) return false;
        paimon::markDynamicPopup(this);
        m_roomId = roomId;
        m_code = std::move(code);

        this->setTitle(tx("Sala Privada", "Private Room"), "goldFont.fnt", 0.65f, 18.f);

        auto* prompt = CCLabelBMFont::create(tx("Contrasena de la sala:", "Room password:"), "bigFont.fnt");
        prompt->setScale(0.36f);
        prompt->setPosition({140.f, 98.f});
        m_mainLayer->addChild(prompt);

        m_passInput = TextInput::create(200.f, tx("Contrasena...", "Password..."), "bigFont.fnt");
        m_passInput->setPasswordMode(true);
        m_passInput->setMaxCharCount(24);
        m_passInput->setScale(0.8f);
        m_passInput->setPosition({140.f, 70.f});
        WeakRef<PaiDrawPasswordPopup> selfRef = this;
        m_passInput->setEnterCallback([selfRef](std::string const&) {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawPasswordPopup*>(ref.data())->submit();
            }
        });
        m_mainLayer->addChild(m_passInput);

        auto* menu = ui::makeZeroMenu();
        m_mainLayer->addChild(menu);

        auto* joinBtn = ui::makeButton(tx("Entrar", "Join"), [selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawPasswordPopup*>(ref.data())->submit();
            }
        }, ui::Btn::Green, 110.f, 0.72f);
        joinBtn->setPosition({140.f, 28.f});
        menu->addChild(joinBtn);
        return true;
    }

    void submit() {
        std::string pw = m_passInput ? m_passInput->getString() : "";
        if (m_roomId > 0) {
            PaiDrawManager::get().joinRoom(m_roomId, pw);
        } else if (!m_code.empty()) {
            PaiDrawManager::get().joinRoomByCode(m_code, pw);
        }
        onClose(nullptr);
    }

    uint32_t m_roomId = 0;
    std::string m_code;
    TextInput* m_passInput = nullptr;
};

} // namespace

// ============================================================================
// PaiDrawLobbyLayer
// ============================================================================

PaiDrawLobbyLayer* PaiDrawLobbyLayer::create() {
    auto* ret = new PaiDrawLobbyLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* PaiDrawLobbyLayer::scene() {
    auto* sc = CCScene::create();
    if (auto* layer = PaiDrawLobbyLayer::create()) sc->addChild(layer);
    return sc;
}

bool PaiDrawLobbyLayer::init() {
    if (!CCLayer::init()) return false;
    this->setID("paidraw-lobby-layer"_spr);
    this->setKeypadEnabled(true);

    buildLayout();

    WeakRef<PaiDrawLobbyLayer> selfRef = this;
    m_connSub = paimon::EventBus::get().subscribe<ConnectionEvent>([selfRef](ConnectionEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                auto* layer = static_cast<PaiDrawLobbyLayer*>(ref.data());
                layer->updateStatusBanner();
                layer->rebuildList();
            }
        });
    });
    m_lobbySub = paimon::EventBus::get().subscribe<LobbyUpdatedEvent>([selfRef](LobbyUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                auto* layer = static_cast<PaiDrawLobbyLayer*>(ref.data());
                layer->updateStatusBanner();
                layer->rebuildList();
            }
        });
    });
    m_roomSub = paimon::EventBus::get().subscribe<RoomUpdatedEvent>([selfRef](RoomUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawLobbyLayer*>(ref.data())->checkAutoEnterRoom();
            }
        });
    });

    PaiDrawManager::get().ensureConnected();
    updateStatusBanner();
    rebuildList();
    return true;
}

void PaiDrawLobbyLayer::onExit() {
    paimon::EventBus::get().unsubscribe(m_connSub);
    paimon::EventBus::get().unsubscribe(m_lobbySub);
    paimon::EventBus::get().unsubscribe(m_roomSub);
    m_connSub = m_lobbySub = m_roomSub = 0;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_codeInput = nullptr;
    CCLayer::onExit();
}

void PaiDrawLobbyLayer::keyBackClicked() {
    onBack(nullptr);
}

void PaiDrawLobbyLayer::buildLayout() {
    auto win = CCDirector::get()->getWinSize();
    ui::decorateScene(this, {0, 102, 255}, true);

    auto* topMenu = ui::makeZeroMenu("lobby-top-menu");
    this->addChild(topMenu, 10);

    auto* backBtn = ui::makeBackButton([this]() { onBack(nullptr); });
    backBtn->setPosition({26.f, win.height - 26.f});
    topMenu->addChild(backBtn);

    // Brand Header
    if (auto* logo = makeModSprite("paim_draw_logo.png"_spr, 32.f)) {
        logo->setPosition({win.width * 0.5f - 82.f, win.height - 24.f});
        this->addChild(logo, 10);
    }
    auto* title = CCLabelBMFont::create("PAIDRAW", "goldFont.fnt");
    title->setScale(0.88f);
    title->setPosition({win.width * 0.5f + 8.f, win.height - 22.f});
    this->addChild(title, 10);

    auto* subtitle = CCLabelBMFont::create(
        tx("Lienzo Multijugador & Estudio", "Multiplayer Canvas & Studio"),
        "bigFont.fnt"
    );
    subtitle->setScale(0.30f);
    subtitle->setColor({185, 230, 255});
    subtitle->setPosition({win.width * 0.5f + 8.f, win.height - 39.f});
    this->addChild(subtitle, 10);

    auto* infoBtn = ui::makeInfoButton(
        "PaiDraw v2",
        tx(
            "<cg>6 Modos:</c> Classic, Speed Blitz, Free Draw, Chain, Animation y Blind.\n"
            "<cy>Solo Studio:</c> dibuja sin conexion con capas, simetria, sellos, animacion y exporta a PNG.\n"
            "<cb>Servidor:</c> Collab Server en tiempo real.",
            "<cg>6 Modes:</c> Classic, Speed Blitz, Free Draw, Chain, Animation & Blind.\n"
            "<cy>Solo Studio:</c> offline art studio with layers, symmetry, stamps, animation & PNG export.\n"
            "<cb>Server:</c> real-time Collab Server."
        ),
        0.7f
    );
    infoBtn->setPosition({win.width - 62.f, win.height - 26.f});
    topMenu->addChild(infoBtn);

    auto* refreshBtn = ui::makeFrameButton("GJ_updateBtn_001.png", 0.78f, [this]() { onRefresh(nullptr); });
    refreshBtn->setPosition({win.width - 28.f, win.height - 26.f});
    topMenu->addChild(refreshBtn);

    // Central native brown GD window
    float const panelW = std::min(480.f, win.width - 40.f);
    float const panelH = std::min(220.f, win.height - 108.f);
    float const panelX = win.width * 0.5f;
    float const panelY = win.height * 0.5f + 4.f;

    auto* panel = makeBrownPanel({panelW, panelH});
    panel->setPosition({panelX, panelY});
    this->addChild(panel, 2);

    // Top status inset inside brown window
    float const innerW = panelW - 28.f;
    auto* statusInset = ui::makeInset({innerW, 28.f}, 85);
    statusInset->setAnchorPoint({0.5f, 0.5f});
    statusInset->setPosition({panelX, panelY + panelH * 0.5f - 24.f});
    this->addChild(statusInset, 3);

    m_statusLabel = CCLabelBMFont::create("Connecting...", "bigFont.fnt");
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setScale(0.36f);
    m_statusLabel->setPosition({panelX - innerW * 0.5f + 10.f, panelY + panelH * 0.5f - 24.f});
    this->addChild(m_statusLabel, 4);

    m_pingLabel = CCLabelBMFont::create("-- ms", "goldFont.fnt");
    m_pingLabel->setAnchorPoint({1.f, 0.5f});
    m_pingLabel->setScale(0.42f);
    m_pingLabel->setPosition({panelX + innerW * 0.5f - 10.f, panelY + panelH * 0.5f - 24.f});
    this->addChild(m_pingLabel, 4);

    // Toolbar row: [ROOMS] [PLAYERS] ... [CODE INPUT] [JOIN]
    float const toolY = panelY + panelH * 0.5f - 54.f;
    auto* panelMenu = ui::makeZeroMenu("lobby-panel-menu");
    this->addChild(panelMenu, 5);

    m_tabRoomsBtn = ui::makeButton(tx("Salas", "Rooms"), [this]() { onTabRooms(nullptr); }, ui::Btn::Cyan, 76.f, 0.66f);
    m_tabRoomsBtn->setPosition({panelX - innerW * 0.5f + 38.f, toolY});
    panelMenu->addChild(m_tabRoomsBtn);

    m_tabPlayersBtn = ui::makeButton(tx("Jugadores", "Players"), [this]() { onTabPlayers(nullptr); }, ui::Btn::Gray, 84.f, 0.66f);
    m_tabPlayersBtn->setPosition({panelX - innerW * 0.5f + 124.f, toolY});
    panelMenu->addChild(m_tabPlayersBtn);

    m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_countLabel->setScale(0.38f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({panelX - innerW * 0.5f + 174.f, toolY});
    this->addChild(m_countLabel, 5);

    m_codeInput = TextInput::create(94.f / 0.72f, tx("Codigo...", "Room code..."), "bigFont.fnt");
    m_codeInput->setScale(0.72f);
    m_codeInput->setMaxCharCount(10);
    m_codeInput->setFilter("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
    m_codeInput->setPosition({panelX + innerW * 0.5f - 108.f, toolY});
    WeakRef<PaiDrawLobbyLayer> selfRef = this;
    m_codeInput->setEnterCallback([selfRef](std::string const&) {
        if (auto ref = selfRef.lock()) {
            static_cast<PaiDrawLobbyLayer*>(ref.data())->onJoinCode(nullptr);
        }
    });
    this->addChild(m_codeInput, 5);

    auto* codeJoinBtn = ui::makeButton(tx("Ir", "Join"), [this]() { onJoinCode(nullptr); }, ui::Btn::Green, 54.f, 0.66f);
    codeJoinBtn->setPosition({panelX + innerW * 0.5f - 28.f, toolY});
    panelMenu->addChild(codeJoinBtn);

    // Warm brown ListBorders well
    float const listH = panelH - 86.f;
    auto* well = makeBrownListWell({innerW, listH}, m_listScroll);
    well->setPosition({panelX, panelY - 29.f});
    this->addChild(well, 4);

    m_viewportRef = well;

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setScale(0.40f);
    m_emptyLabel->setColor({255, 232, 200});
    m_emptyLabel->setPosition({panelX, panelY - 29.f});
    this->addChild(m_emptyLabel, 6);

    // Bottom action dock
    float const dockY = 27.f;
    auto* botMenu = ui::makeZeroMenu("lobby-bottom-menu");
    this->addChild(botMenu, 10);

    auto* createBtn = ui::makeButton(tx("Crear Sala", "Create Room"), [this]() { onCreateRoom(nullptr); }, ui::Btn::Green, 134.f, 0.78f);
    auto* quickBtn = ui::makeButton(tx("Partida Rapida", "Quick Play"), [this]() { onQuickPlay(nullptr); }, ui::Btn::Cyan, 136.f, 0.78f);
    auto* studioBtn = ui::makeButton(tx("Solo Studio", "Solo Studio"), [this]() { onSoloStudio(nullptr); }, ui::Btn::Pink, 128.f, 0.78f);

    ui::layoutButtonRow({createBtn, quickBtn, studioBtn}, 24.f, win.width - 24.f, dockY, 14.f, ui::RowAlign::Center);
    botMenu->addChild(createBtn);
    botMenu->addChild(quickBtn);
    botMenu->addChild(studioBtn);
}

void PaiDrawLobbyLayer::updateStatusBanner() {
    auto st = PaiDrawManager::get().snapshot();
    if (m_statusLabel) {
        if (st.connecting) {
            m_statusLabel->setString(tx("Conectando a node.akiomae.xyz...", "Connecting to node.akiomae.xyz..."));
            m_statusLabel->setColor(ui::palette::gold);
        } else if (st.connected) {
            m_statusLabel->setString(fmt::format(fmt::runtime(tx("En linea como {}", "Online as {}")), st.displayName).c_str());
            m_statusLabel->setColor(ui::palette::success);
        } else {
            m_statusLabel->setString(tx("Sin conexion - Usa Solo Studio o Reintentar", "Offline - Try Solo Studio or Refresh"));
            m_statusLabel->setColor(ui::palette::danger);
        }
        ui::shrinkLabelToFit(m_statusLabel, 280.f);
    }
    if (m_pingLabel) {
        if (st.connected && st.pingMs > 0) {
            m_pingLabel->setString(fmt::format("{} ms | {} online", st.pingMs, st.onlineCount).c_str());
        } else if (st.connected) {
            m_pingLabel->setString(fmt::format("{} online", st.onlineCount).c_str());
        } else {
            m_pingLabel->setString("offline");
        }
    }
    if (m_countLabel) {
        if (m_showPlayersTab) {
            m_countLabel->setString(fmt::format("({})", st.onlinePlayers.size()).c_str());
        } else {
            m_countLabel->setString(fmt::format("({})", st.rooms.size()).c_str());
        }
    }
}

void PaiDrawLobbyLayer::rebuildList() {
    if (!m_listScroll || !m_viewportRef) return;
    auto st = PaiDrawManager::get().snapshot();

    auto* content = m_listScroll->m_contentLayer;
    content->removeAllChildrenWithCleanup(true);

    float const w = m_listScroll->getContentSize().width;
    float const viewH = m_listScroll->getContentSize().height;
    float const rowH = 44.f;

    if (!m_showPlayersTab) {
        if (st.rooms.empty()) {
            content->setContentSize({w, viewH});
            m_listScroll->moveToTop();
            if (m_emptyLabel) {
                m_emptyLabel->setVisible(true);
                m_emptyLabel->setString(
                    st.connected
                        ? tx("No hay salas activas. Crea una o abre Solo Studio!", "No active rooms. Create one or open Solo Studio!")
                        : tx("Conectando al servidor...", "Connecting to server...")
                );
                ui::shrinkLabelToFit(m_emptyLabel, w - 24.f);
            }
            return;
        }
        if (m_emptyLabel) m_emptyLabel->setVisible(false);

        float totalH = std::max(viewH, static_cast<float>(st.rooms.size()) * rowH);
        content->setContentSize({w, totalH});

        for (size_t i = 0; i < st.rooms.size(); ++i) {
            auto const& room = st.rooms[i];
            float y = totalH - (static_cast<float>(i) + 1.f) * rowH;

            auto* row = makeAlternatingRowBg(w, rowH, i);
            row->setPosition({0.f, y});
            content->addChild(row);

            if (auto* modeSpr = makeModSprite(modeSpriteName(room.config.mode), 28.f)) {
                modeSpr->setPosition({22.f, rowH * 0.5f});
                row->addChild(modeSpr, 2);
            }

            std::string titleText = room.config.name;
            if (room.hasPassword) titleText += " [LOCK]";
            auto* nameLbl = CCLabelBMFont::create(titleText.c_str(), "bigFont.fnt");
            nameLbl->setAnchorPoint({0.f, 0.5f});
            nameLbl->setScale(0.42f);
            nameLbl->setPosition({44.f, 29.f});
            ui::shrinkLabelToFit(nameLbl, w - 160.f);
            row->addChild(nameLbl, 2);

            std::string meta = fmt::format(
                "{} | #{} | {}/{} | {} | {}",
                modeLabel(room.config.mode),
                room.code,
                room.playerCount(),
                room.config.maxPlayers,
                languageLabel(room.config.language),
                room.state == RoomState::InGame ? tx("En juego", "In Game") : tx("Esperando", "Waiting")
            );
            auto* metaLbl = CCLabelBMFont::create(meta.c_str(), "goldFont.fnt");
            metaLbl->setAnchorPoint({0.f, 0.5f});
            metaLbl->setScale(0.34f);
            metaLbl->setPosition({44.f, 12.f});
            ui::shrinkLabelToFit(metaLbl, w - 160.f);
            row->addChild(metaLbl, 2);

            auto* rowMenu = ViewportClippedMenu::create(m_viewportRef);
            rowMenu->setPosition({0.f, 0.f});
            row->addChild(rowMenu, 3);

            bool full = room.playerCount() >= room.config.maxPlayers;
            uint32_t rid = room.id;
            bool hasPw = room.hasPassword;
            auto* joinBtn = ui::makeButton(
                full ? tx("Llena", "Full") : tx("Unirse", "Join"),
                [this, rid, hasPw]() { onJoinRoomItem(rid, hasPw); },
                full ? ui::Btn::Gray : ui::Btn::Green,
                68.f,
                0.62f
            );
            joinBtn->setEnabled(!full);
            joinBtn->setPosition({w - 44.f, rowH * 0.5f});
            rowMenu->addChild(joinBtn);
        }
    } else {
        if (st.onlinePlayers.empty()) {
            content->setContentSize({w, viewH});
            m_listScroll->moveToTop();
            if (m_emptyLabel) {
                m_emptyLabel->setVisible(true);
                m_emptyLabel->setString(tx("Sin jugadores en linea", "No players online"));
            }
            return;
        }
        if (m_emptyLabel) m_emptyLabel->setVisible(false);

        float totalH = std::max(viewH, static_cast<float>(st.onlinePlayers.size()) * rowH);
        content->setContentSize({w, totalH});

        for (size_t i = 0; i < st.onlinePlayers.size(); ++i) {
            auto const& p = st.onlinePlayers[i];
            float y = totalH - (static_cast<float>(i) + 1.f) * rowH;

            auto* row = makeAlternatingRowBg(w, rowH, i);
            row->setPosition({0.f, y});
            content->addChild(row);

            auto* av = makePlayerAvatar(p, 28.f);
            av->setPosition({22.f, rowH * 0.5f});
            row->addChild(av, 2);

            auto* nameLbl = CCLabelBMFont::create(p.name.c_str(), "bigFont.fnt");
            nameLbl->setAnchorPoint({0.f, 0.5f});
            nameLbl->setScale(0.42f);
            nameLbl->setPosition({44.f, 28.f});
            ui::shrinkLabelToFit(nameLbl, w - 130.f);
            row->addChild(nameLbl, 2);

            auto* stLbl = CCLabelBMFont::create(statusLabel(p.status), "goldFont.fnt");
            stLbl->setAnchorPoint({0.f, 0.5f});
            stLbl->setScale(0.34f);
            stLbl->setPosition({44.f, 12.f});
            row->addChild(stLbl, 2);

            if (p.pingMs > 0) {
                auto* pingLbl = CCLabelBMFont::create(fmt::format("{} ms", p.pingMs).c_str(), "chatFont.fnt");
                pingLbl->setAnchorPoint({1.f, 0.5f});
                pingLbl->setScale(0.55f);
                pingLbl->setColor({200, 240, 200});
                pingLbl->setPosition({w - 14.f, rowH * 0.5f});
                row->addChild(pingLbl, 2);
            }
        }
    }

    m_listScroll->moveToTop();
}

void PaiDrawLobbyLayer::checkAutoEnterRoom() {
    if (m_navigatingToRoom) return;
    auto st = PaiDrawManager::get().snapshot();
    if (st.currentRoomId != 0) {
        m_navigatingToRoom = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.22f, PaiDrawRoomLayer::scene()));
    }
}

void PaiDrawLobbyLayer::onTabRooms(CCObject*) {
    m_showPlayersTab = false;
    updateButtonTextInPlace(m_tabRoomsBtn, tx("Salas", "Rooms"), ui::Btn::Cyan, 68.f);
    updateButtonTextInPlace(m_tabPlayersBtn, tx("Jugadores", "Players"), ui::Btn::Gray, 76.f);
    updateStatusBanner();
    rebuildList();
}

void PaiDrawLobbyLayer::onTabPlayers(CCObject*) {
    m_showPlayersTab = true;
    updateButtonTextInPlace(m_tabRoomsBtn, tx("Salas", "Rooms"), ui::Btn::Gray, 68.f);
    updateButtonTextInPlace(m_tabPlayersBtn, tx("Jugadores", "Players"), ui::Btn::Cyan, 76.f);
    updateStatusBanner();
    rebuildList();
}

void PaiDrawLobbyLayer::onJoinCode(CCObject*) {
    if (!m_codeInput) return;
    std::string code = m_codeInput->getString();
    geode::utils::string::trimIP(code);
    if (code.empty()) {
        PaimonNotify::show(tx("Escribe el codigo de sala", "Enter a room code"), geode::NotificationIcon::Info);
        return;
    }
    PaiDrawManager::get().joinRoomByCode(code);
}

void PaiDrawLobbyLayer::onJoinRoomItem(uint32_t roomId, bool hasPassword) {
    if (hasPassword) {
        if (auto* pop = PaiDrawPasswordPopup::create(roomId)) pop->show();
    } else {
        PaiDrawManager::get().joinRoom(roomId);
    }
}

void PaiDrawLobbyLayer::onCreateRoom(CCObject*) {
    if (auto* pop = PaiDrawCreateRoomPopup::create(false)) pop->show();
}

void PaiDrawLobbyLayer::onQuickPlay(CCObject*) {
    auto st = PaiDrawManager::get().snapshot();
    for (auto const& r : st.rooms) {
        if (!r.hasPassword && r.playerCount() < r.config.maxPlayers && r.state == RoomState::Waiting) {
            PaiDrawManager::get().joinRoom(r.id);
            return;
        }
    }
    for (auto const& r : st.rooms) {
        if (!r.hasPassword && r.playerCount() < r.config.maxPlayers) {
            PaiDrawManager::get().joinRoom(r.id);
            return;
        }
    }
    RoomConfig cfg;
    cfg.name = fmt::format("{}'s Room", st.displayName.empty() ? "GD" : st.displayName);
    cfg.mode = GameMode::Classic;
    cfg.maxPlayers = 8;
    cfg.rounds = 4;
    cfg.roundTimeSeconds = 80;
    cfg.language = Localization::get().getLanguage() == Localization::Language::SPANISH
        ? WordLanguage::Spanish
        : WordLanguage::English;
    PaiDrawManager::get().createRoom(cfg);
}

void PaiDrawLobbyLayer::onSoloStudio(CCObject*) {
    PaiDrawManager::get().enterSoloStudio();
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.22f, PaiDrawGameLayer::scene()));
}

void PaiDrawLobbyLayer::onRefresh(CCObject*) {
    PaiDrawManager::get().refreshLobby();
    updateStatusBanner();
    rebuildList();
}

void PaiDrawLobbyLayer::onBack(CCObject*) {
    PaiDrawManager::get().disconnect();
    CCDirector::get()->popScene();
}

// ============================================================================
// PaiDrawRoomsLayer (compat wrapper)
// ============================================================================

PaiDrawRoomsLayer* PaiDrawRoomsLayer::create() {
    auto* ret = new PaiDrawRoomsLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* PaiDrawRoomsLayer::scene() {
    return PaiDrawLobbyLayer::scene();
}

bool PaiDrawRoomsLayer::init() {
    if (!CCLayer::init()) return false;
    if (auto* lobby = PaiDrawLobbyLayer::create()) {
        this->addChild(lobby);
    }
    return true;
}

// ============================================================================
// PaiDrawCreateRoomPopup (native 460x300 PaimonPopup)
// ============================================================================

PaiDrawCreateRoomPopup* PaiDrawCreateRoomPopup::create(bool editMode) {
    auto* ret = new PaiDrawCreateRoomPopup();
    if (ret && ret->init(editMode)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaiDrawCreateRoomPopup::init(bool editMode) {
    constexpr float kW = 460.f;
    constexpr float kH = 300.f;
    if (!PaimonPopup::init(kW, kH)) return false;
    paimon::markDynamicPopup(this);
    m_editMode = editMode;

    this->setTitle(
        editMode ? tx("Configurar Sala", "Room Settings") : tx("Crear Sala", "Create Room"),
        "goldFont.fnt", 0.7f, 20.f
    );
    this->addInfoButton(
        tx("Modos de PaiDraw", "PaiDraw Modes"),
        tx(
            "<cg>Classic:</c> elige palabra y dibuja.\n"
            "<co>Speed Blitz:</c> rondas turbo de 30s.\n"
            "<cg>Free Draw:</c> lienzo abierto colaborativo.\n"
            "<cp>Chain:</c> telefono descompuesto ilustrado.\n"
            "<cb>Animation:</c> animacion frame por frame.\n"
            "<cr>Blind:</c> dibuja sin ver el lienzo!",
            "<cg>Classic:</c> pick a word & draw.\n"
            "<co>Speed Blitz:</c> turbo 30s rounds.\n"
            "<cg>Free Draw:</c> shared open canvas.\n"
            "<cp>Chain:</c> illustrated telephone game.\n"
            "<cb>Animation:</c> frame-by-frame flipbook.\n"
            "<cr>Blind:</c> sketch without seeing!"
        )
    );

    loadInitialValues();

    auto* menu = ui::makeZeroMenu("create-room-menu");
    m_mainLayer->addChild(menu, 4);

    // Row 1: Room Name + Password + Private toggle (y = 240)
    m_nameInput = TextInput::create(192.f / 0.72f, tx("Nombre de sala...", "Room name..."), "bigFont.fnt");
    m_nameInput->setScale(0.72f);
    m_nameInput->setMaxCharCount(28);
    m_nameInput->setPosition({134.f, 240.f});
    m_mainLayer->addChild(m_nameInput, 3);

    m_passwordInput = TextInput::create(114.f / 0.72f, tx("Clave (opc.)", "Pass (opt.)"), "bigFont.fnt");
    m_passwordInput->setScale(0.72f);
    m_passwordInput->setMaxCharCount(20);
    m_passwordInput->setPosition({296.f, 240.f});
    m_mainLayer->addChild(m_passwordInput, 3);

    auto* privLbl = CCLabelBMFont::create(tx("Privada", "Private"), "goldFont.fnt");
    privLbl->setScale(0.36f);
    privLbl->setPosition({402.f, 254.f});
    m_mainLayer->addChild(privLbl, 3);

    WeakRef<PaiDrawCreateRoomPopup> selfRef = this;
    m_privateToggle = ui::makeToggle(m_isPrivate, [selfRef](bool val) {
        if (auto ref = selfRef.lock()) {
            static_cast<PaiDrawCreateRoomPopup*>(ref.data())->m_isPrivate = val;
        }
    }, 0.65f);
    m_privateToggle->setPosition({402.f, 234.f});
    menu->addChild(m_privateToggle);

    // Row 2: 6 Game Mode icon cards (y = 188)
    auto* modeInset = ui::makeInset({404.f, 68.f}, 85);
    modeInset->setAnchorPoint({0.5f, 0.5f});
    modeInset->setPosition({kW * 0.5f, 184.f});
    m_mainLayer->addChild(modeInset, 2);

    constexpr GameMode kModes[6] = {
        GameMode::Classic, GameMode::Speed, GameMode::FreeDraw,
        GameMode::Chain, GameMode::Animation, GameMode::Blind
    };
    float const startX = 64.f;
    float const stepX = 66.f;
    for (int i = 0; i < 6; ++i) {
        GameMode gm = kModes[i];
        float cx = startX + i * stepX;

        auto* spr = makeModSprite(modeSpriteName(gm), 32.f);
        if (!spr) spr = makeNativeSprite("GJ_paintBtn_001.png", 32.f);
        auto* cbNode = CCMenuItemExt::createSpriteExtra(spr, [selfRef, gm](CCMenuItemSpriteExtra*) {
            if (auto ref = selfRef.lock()) {
                auto* pop = static_cast<PaiDrawCreateRoomPopup*>(ref.data());
                pop->m_mode = gm;
                if (gm == GameMode::Speed) pop->m_timeSeconds = 30;
                else if (gm == GameMode::FreeDraw || gm == GameMode::Animation) pop->m_timeSeconds = 180;
                else if (pop->m_timeSeconds == 30 || pop->m_timeSeconds == 180) pop->m_timeSeconds = 80;
                pop->refreshSelectionVisuals();
            }
        });
        cbNode->setID(fmt::format("mode-{}", i));
        cbNode->setPosition({cx, 192.f});
        menu->addChild(cbNode);
        m_modeBtns.push_back(cbNode);

        auto* ring = makeNativeSprite("GJ_select_001.png", 40.f);
        if (ring) {
            ring->setPosition({cx, 192.f});
            m_mainLayer->addChild(ring, 3);
        }
        m_modeRings.push_back(ring);

        auto* lbl = CCLabelBMFont::create(modeLabel(gm), "bigFont.fnt");
        lbl->setScale(0.24f);
        lbl->setPosition({cx, 168.f});
        ui::shrinkLabelToFit(lbl, 60.f);
        m_mainLayer->addChild(lbl, 3);
    }

    m_modeDescLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_modeDescLabel->setScale(0.36f);
    m_modeDescLabel->setPosition({kW * 0.5f, 140.f});
    m_mainLayer->addChild(m_modeDescLabel, 3);

    // Row 3: Option pill cyclers (Rounds, Time, Language, Category) at y = 112
    m_roundsBtn = ui::makeButton("", [selfRef]() {
        if (auto ref = selfRef.lock()) {
            auto* p = static_cast<PaiDrawCreateRoomPopup*>(ref.data());
            static constexpr int opts[] = {2, 4, 6, 8, 10};
            int next = opts[0];
            for (int i = 0; i < 5; ++i) {
                if (opts[i] == p->m_rounds) { next = opts[(i + 1) % 5]; break; }
            }
            p->m_rounds = next;
            p->refreshSelectionVisuals();
        }
    }, ui::Btn::Blue, 94.f, 0.65f);
    m_roundsBtn->setPosition({82.f, 112.f});
    menu->addChild(m_roundsBtn);

    m_timeBtn = ui::makeButton("", [selfRef]() {
        if (auto ref = selfRef.lock()) {
            auto* p = static_cast<PaiDrawCreateRoomPopup*>(ref.data());
            static constexpr int opts[] = {30, 45, 60, 80, 120, 180};
            int next = opts[0];
            for (int i = 0; i < 6; ++i) {
                if (opts[i] == p->m_timeSeconds) { next = opts[(i + 1) % 6]; break; }
            }
            p->m_timeSeconds = next;
            p->refreshSelectionVisuals();
        }
    }, ui::Btn::Blue, 94.f, 0.65f);
    m_timeBtn->setPosition({182.f, 112.f});
    menu->addChild(m_timeBtn);

    m_langBtn = ui::makeButton("", [selfRef]() {
        if (auto ref = selfRef.lock()) {
            auto* p = static_cast<PaiDrawCreateRoomPopup*>(ref.data());
            if (p->m_language == WordLanguage::Spanish) p->m_language = WordLanguage::English;
            else if (p->m_language == WordLanguage::English) p->m_language = WordLanguage::Both;
            else p->m_language = WordLanguage::Spanish;
            p->refreshSelectionVisuals();
        }
    }, ui::Btn::Cyan, 92.f, 0.65f);
    m_langBtn->setPosition({280.f, 112.f});
    menu->addChild(m_langBtn);

    m_catBtn = ui::makeButton("", [selfRef]() {
        if (auto ref = selfRef.lock()) {
            auto* p = static_cast<PaiDrawCreateRoomPopup*>(ref.data());
            int cur = static_cast<int>(p->m_category);
            p->m_category = static_cast<WordCategory>((cur + 1) % 7);
            p->refreshSelectionVisuals();
        }
    }, ui::Btn::Cyan, 94.f, 0.65f);
    m_catBtn->setPosition({378.f, 112.f});
    menu->addChild(m_catBtn);

    // Row 4: Max Players slider at y = 72
    m_playerValueLabel = CCLabelBMFont::create("8 Players", "bigFont.fnt");
    m_playerValueLabel->setScale(0.36f);
    m_playerValueLabel->setAnchorPoint({0.f, 0.5f});
    m_playerValueLabel->setPosition({44.f, 74.f});
    m_mainLayer->addChild(m_playerValueLabel, 3);

    m_playerSlider = Slider::create(this, menu_selector(PaiDrawCreateRoomPopup::onPlayersSlider), 0.72f);
    m_playerSlider->setPosition({280.f, 74.f});
    m_playerSlider->setValue(static_cast<float>(m_maxPlayers - 2) / static_cast<float>(kMaxRoomPlayers - 2));
    m_mainLayer->addChild(m_playerSlider, 3);

    // Footer Confirm button
    auto* confirmBtn = ui::makeButton(
        editMode ? tx("Guardar Cambios", "Save Changes") : tx("Crear y Entrar", "Create & Join"),
        [selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawCreateRoomPopup*>(ref.data())->onConfirm(nullptr);
            }
        },
        ui::Btn::Green, 168.f, 0.76f
    );
    confirmBtn->setPosition({kW * 0.5f, 28.f});
    menu->addChild(confirmBtn);

    auto st = PaiDrawManager::get().snapshot();
    if (editMode) {
        m_nameInput->setString(st.currentRoom.config.name);
        m_passwordInput->setString(st.currentRoom.config.password);
    } else {
        m_nameInput->setString(fmt::format("{}'s Room", st.displayName.empty() ? "GD" : st.displayName));
    }

    refreshSelectionVisuals();
    return true;
}

void PaiDrawCreateRoomPopup::loadInitialValues() {
    auto st = PaiDrawManager::get().snapshot();
    if (m_editMode && st.currentRoomId != 0) {
        m_mode = st.currentRoom.config.mode;
        m_rounds = st.currentRoom.config.rounds;
        m_timeSeconds = st.currentRoom.config.roundTimeSeconds;
        m_language = st.currentRoom.config.language;
        m_category = st.currentRoom.config.category;
        m_maxPlayers = st.currentRoom.config.maxPlayers;
        m_isPrivate = st.currentRoom.config.isPrivate;
    } else {
        m_language = Localization::get().getLanguage() == Localization::Language::SPANISH
            ? WordLanguage::Spanish
            : WordLanguage::English;
    }
}

void PaiDrawCreateRoomPopup::onPlayersSlider(CCObject*) {
    if (!m_playerSlider) return;
    float v = std::clamp(m_playerSlider->getValue(), 0.f, 1.f);
    m_maxPlayers = 2 + static_cast<int>(std::round(v * static_cast<float>(kMaxRoomPlayers - 2)));
    refreshSelectionVisuals();
}

void PaiDrawCreateRoomPopup::refreshSelectionVisuals() {
    constexpr GameMode kModes[6] = {
        GameMode::Classic, GameMode::Speed, GameMode::FreeDraw,
        GameMode::Chain, GameMode::Animation, GameMode::Blind
    };
    for (size_t i = 0; i < m_modeRings.size() && i < 6; ++i) {
        if (m_modeRings[i]) m_modeRings[i]->setVisible(kModes[i] == m_mode);
    }
    if (m_modeDescLabel) {
        char const* desc = "";
        switch (m_mode) {
            case GameMode::Speed:
                desc = tx("Speed Blitz: rondas rapidas sin espera!", "Speed Blitz: rapid-fire rounds!");
                break;
            case GameMode::FreeDraw:
                desc = tx("Free Draw: lienzo compartido con temas!", "Free Draw: collaborative prompt canvas!");
                break;
            case GameMode::Chain:
                desc = tx("Chain: escribe, dibuja, adivina y rie!", "Chain: write, draw, guess & reveal!");
                break;
            case GameMode::Animation:
                desc = tx("Animation: crea un flipbook de 12 frames!", "Animation: 12-frame collaborative flipbook!");
                break;
            case GameMode::Blind:
                desc = tx("Blind Sketch: dibuja a ciegas con estela breve!", "Blind Sketch: draw without seeing the canvas!");
                break;
            default:
                desc = tx("Classic: elige palabra, dibuja y adivina!", "Classic: pick a word, draw & guess!");
                break;
        }
        m_modeDescLabel->setString(desc);
        ui::shrinkLabelToFit(m_modeDescLabel, 400.f);
    }
    if (m_roundsBtn) {
        updateButtonTextInPlace(m_roundsBtn, fmt::format(fmt::runtime(tx("{} Rondas", "{} Rounds")), m_rounds).c_str(), ui::Btn::Blue, 84.f);
    }
    if (m_timeBtn) {
        updateButtonTextInPlace(m_timeBtn, fmt::format("{}s", m_timeSeconds).c_str(), ui::Btn::Blue, 84.f);
    }
    if (m_langBtn) {
        updateButtonTextInPlace(m_langBtn, fmt::format(fmt::runtime(tx("Idioma: {}", "Lang: {}")), languageLabel(m_language)).c_str(), ui::Btn::Cyan, 82.f);
    }
    if (m_catBtn) {
        updateButtonTextInPlace(m_catBtn, fmt::format(fmt::runtime(tx("Tema: {}", "Cat: {}")), categoryLabel(m_category)).c_str(), ui::Btn::Cyan, 84.f);
    }
    if (m_playerValueLabel) {
        m_playerValueLabel->setString(fmt::format(fmt::runtime(tx("Max {} jugadores", "Max {} players")), m_maxPlayers).c_str());
    }
}

void PaiDrawCreateRoomPopup::onConfirm(CCObject*) {
    RoomConfig cfg;
    cfg.name = sanitizeRoomName(m_nameInput ? m_nameInput->getString() : "");
    if (cfg.name.empty()) cfg.name = "PaiDraw Room";
    cfg.password = m_passwordInput ? m_passwordInput->getString() : "";
    cfg.mode = m_mode;
    cfg.rounds = m_rounds;
    cfg.roundTimeSeconds = m_timeSeconds;
    cfg.language = m_language;
    cfg.category = m_category;
    cfg.maxPlayers = m_maxPlayers;
    cfg.isPrivate = m_isPrivate;

    if (m_editMode) {
        PaiDrawManager::get().updateRoomConfig(cfg);
    } else {
        PaiDrawManager::get().createRoom(cfg);
    }
    onClose(nullptr);
}

void PaiDrawCreateRoomPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_nameInput = nullptr;
    m_passwordInput = nullptr;
    PaimonPopup::onClose(sender);
}

// ============================================================================
// PaiDrawRoomLayer (Waiting Room)
// ============================================================================

PaiDrawRoomLayer* PaiDrawRoomLayer::create() {
    auto* ret = new PaiDrawRoomLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* PaiDrawRoomLayer::scene() {
    auto* sc = CCScene::create();
    if (auto* l = PaiDrawRoomLayer::create()) sc->addChild(l);
    return sc;
}

bool PaiDrawRoomLayer::init() {
    if (!CCLayer::init()) return false;
    this->setID("paidraw-room-layer"_spr);
    this->setKeypadEnabled(true);

    buildLayout();

    WeakRef<PaiDrawRoomLayer> selfRef = this;
    m_roomSub = paimon::EventBus::get().subscribe<RoomUpdatedEvent>([selfRef](RoomUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawRoomLayer*>(ref.data())->refreshAll();
            }
        });
    });
    m_chatSub = paimon::EventBus::get().subscribe<ChatUpdatedEvent>([selfRef](ChatUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawRoomLayer*>(ref.data())->rebuildChat();
            }
        });
    });

    refreshAll();
    return true;
}

void PaiDrawRoomLayer::onExit() {
    paimon::EventBus::get().unsubscribe(m_roomSub);
    paimon::EventBus::get().unsubscribe(m_chatSub);
    m_roomSub = m_chatSub = 0;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_chatInput = nullptr;
    CCLayer::onExit();
}

void PaiDrawRoomLayer::keyBackClicked() {
    onBack(nullptr);
}

void PaiDrawRoomLayer::buildLayout() {
    auto win = CCDirector::get()->getWinSize();
    ui::decorateScene(this, {25, 115, 215}, true);

    auto* menu = ui::makeZeroMenu("room-menu");
    this->addChild(menu, 10);

    auto* backBtn = ui::makeBackButton([this]() { onBack(nullptr); });
    backBtn->setPosition({26.f, win.height - 26.f});
    menu->addChild(backBtn);

    m_roomTitleLabel = CCLabelBMFont::create("Room", "goldFont.fnt");
    m_roomTitleLabel->setScale(0.75f);
    m_roomTitleLabel->setPosition({win.width * 0.5f, win.height - 22.f});
    this->addChild(m_roomTitleLabel, 10);

    m_metaLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_metaLabel->setScale(0.32f);
    m_metaLabel->setColor({185, 235, 255});
    m_metaLabel->setPosition({win.width * 0.5f, win.height - 40.f});
    this->addChild(m_metaLabel, 10);

    // Copyable code pill top-right
    auto* copyBtn = ui::makeButton("#------", [this]() { onCopyCode(nullptr); }, ui::Btn::Cyan, 104.f, 0.62f, "bigFont.fnt");
    copyBtn->setPosition({win.width - 66.f, win.height - 26.f});
    menu->addChild(copyBtn);
    if (auto* btnSpr = typeinfo_cast<ButtonSprite*>(copyBtn->getNormalImage())) {
        m_codeLabel = btnSpr->m_label;
    }

    // Left: Players Panel
    float const contentH = std::min(206.f, win.height - 110.f);
    float const leftW = 248.f;
    float const rightW = std::min(252.f, win.width - leftW - 44.f);
    float const gap = 14.f;
    float const totalW = leftW + gap + rightW;
    float const startX = win.width * 0.5f - totalW * 0.5f;
    float const centerY = win.height * 0.5f + 4.f;

    auto* leftBg = makeBrownPanel({leftW, contentH});
    leftBg->setPosition({startX + leftW * 0.5f, centerY});
    this->addChild(leftBg, 2);

    auto* playersHdr = CCLabelBMFont::create(tx("Jugadores", "Players"), "goldFont.fnt");
    playersHdr->setScale(0.48f);
    playersHdr->setPosition({startX + leftW * 0.5f, centerY + contentH * 0.5f - 16.f});
    this->addChild(playersHdr, 3);

    auto* pWell = makeBrownListWell({leftW - 22.f, contentH - 38.f}, m_playerScroll);
    pWell->setPosition({startX + leftW * 0.5f, centerY - 10.f});
    this->addChild(pWell, 4);
    m_playerViewportRef = pWell;

    // Right: Chat Panel
    float const rightCenterX = startX + leftW + gap + rightW * 0.5f;
    auto* rightBg = makeBrownPanel({rightW, contentH});
    rightBg->setPosition({rightCenterX, centerY});
    this->addChild(rightBg, 2);

    auto* chatHdr = CCLabelBMFont::create(tx("Chat de Sala", "Room Chat"), "goldFont.fnt");
    chatHdr->setScale(0.48f);
    chatHdr->setPosition({rightCenterX, centerY + contentH * 0.5f - 16.f});
    this->addChild(chatHdr, 3);

    auto* cWell = makeBrownListWell({rightW - 22.f, contentH - 68.f}, m_chatScroll);
    cWell->setPosition({rightCenterX, centerY + 6.f});
    this->addChild(cWell, 4);

    float const chatInputW = rightW - 76.f;
    m_chatInput = TextInput::create(chatInputW / 0.68f, tx("Escribe...", "Message..."), "bigFont.fnt");
    m_chatInput->setScale(0.68f);
    m_chatInput->setMaxCharCount(160);
    m_chatInput->setPosition({rightCenterX - 24.f, centerY - contentH * 0.5f + 22.f});
    WeakRef<PaiDrawRoomLayer> selfRef = this;
    m_chatInput->setEnterCallback([selfRef](std::string const&) {
        if (auto ref = selfRef.lock()) {
            static_cast<PaiDrawRoomLayer*>(ref.data())->onSendChat(nullptr);
        }
    });
    this->addChild(m_chatInput, 5);

    auto* sendBtn = ui::makeButton(tx("Enviar", "Send"), [this]() { onSendChat(nullptr); }, ui::Btn::Green, 48.f, 0.62f);
    sendBtn->setPosition({rightCenterX + rightW * 0.5f - 36.f, centerY - contentH * 0.5f + 22.f});
    menu->addChild(sendBtn);

    // Bottom Action Bar
    m_readyBtn = ui::makeButton(tx("Listo", "Ready"), [this]() { onReady(nullptr); }, ui::Btn::Cyan, 114.f, 0.76f);
    m_startBtn = ui::makeButton(tx("Iniciar!", "Start!"), [this]() { onStart(nullptr); }, ui::Btn::Green, 126.f, 0.76f);
    m_settingsBtn = ui::makeButton(tx("Ajustes", "Settings"), [this]() { onSettings(nullptr); }, ui::Btn::Blue, 114.f, 0.76f);

    ui::layoutButtonRow({m_readyBtn, m_startBtn, m_settingsBtn}, 30.f, win.width - 30.f, 27.f, 14.f, ui::RowAlign::Center);
    menu->addChild(m_readyBtn);
    menu->addChild(m_startBtn);
    menu->addChild(m_settingsBtn);
}

void PaiDrawRoomLayer::refreshAll() {
    if (m_leaving) return;
    auto st = PaiDrawManager::get().snapshot();
    if (st.currentRoomId == 0) {
        m_leaving = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawLobbyLayer::scene()));
        return;
    }

    if (st.currentRoom.state == RoomState::InGame && !m_enteringGame) {
        m_enteringGame = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.22f, PaiDrawGameLayer::scene()));
        return;
    }

    if (m_roomTitleLabel) {
        m_roomTitleLabel->setString(st.currentRoom.config.name.c_str());
        ui::shrinkLabelToFit(m_roomTitleLabel, 240.f);
    }
    if (m_codeLabel) {
        m_codeLabel->setString(fmt::format("#{}", st.currentRoom.code).c_str());
    }
    if (m_metaLabel) {
        m_metaLabel->setString(fmt::format(
            "{} | {}R | {}s | {} | {}",
            modeLabel(st.currentRoom.config.mode),
            st.currentRoom.config.rounds,
            st.currentRoom.config.roundTimeSeconds,
            languageLabel(st.currentRoom.config.language),
            categoryLabel(st.currentRoom.config.category)
        ).c_str());
    }

    bool isHost = (st.currentRoom.hostId == st.localAccountID);
    bool isReady = false;
    for (auto const& p : st.currentRoom.players) {
        if (p.accountID == st.localAccountID) { isReady = p.ready; break; }
    }
    if (m_readyBtn) {
        updateButtonTextInPlace(m_readyBtn, isReady ? tx("Listo!", "Ready!") : tx("Listo", "Ready"), isReady ? ui::Btn::Green : ui::Btn::Gray, 96.f);
    }
    if (m_startBtn) {
        m_startBtn->setVisible(isHost);
        bool soloAllowed = (st.currentRoom.config.mode == GameMode::FreeDraw || st.currentRoom.config.mode == GameMode::Animation);
        bool canStart = soloAllowed || st.currentRoom.playerCount() >= 2;
        m_startBtn->setEnabled(canStart);
        ui::setButtonSkin(m_startBtn, canStart ? ui::Btn::Green : ui::Btn::Gray);
    }
    if (m_settingsBtn) {
        m_settingsBtn->setVisible(isHost);
    }

    rebuildPlayers();
    rebuildChat();
}

void PaiDrawRoomLayer::rebuildPlayers() {
    if (!m_playerScroll || !m_playerViewportRef) return;
    auto st = PaiDrawManager::get().snapshot();
    auto* content = m_playerScroll->m_contentLayer;
    content->removeAllChildrenWithCleanup(true);

    float const w = m_playerScroll->getContentSize().width;
    float const viewH = m_playerScroll->getContentSize().height;
    float const rowH = 38.f;
    float const totalH = std::max(viewH, static_cast<float>(st.currentRoom.players.size()) * rowH);
    content->setContentSize({w, totalH});

    bool isHost = (st.currentRoom.hostId == st.localAccountID);

    for (size_t i = 0; i < st.currentRoom.players.size(); ++i) {
        auto const& p = st.currentRoom.players[i];
        float y = totalH - (static_cast<float>(i) + 1.f) * rowH;

        auto* row = makeAlternatingRowBg(w, rowH, i);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* av = makePlayerAvatar(p, 26.f);
        av->setPosition({20.f, rowH * 0.5f});
        row->addChild(av, 2);

        std::string label = p.name;
        if (p.host) label += " [HOST]";
        auto* nLbl = CCLabelBMFont::create(label.c_str(), "bigFont.fnt");
        nLbl->setAnchorPoint({0.f, 0.5f});
        nLbl->setScale(0.38f);
        nLbl->setPosition({40.f, 24.f});
        ui::shrinkLabelToFit(nLbl, w - 104.f);
        row->addChild(nLbl, 2);

        auto* rLbl = CCLabelBMFont::create(p.ready ? tx("LISTO", "READY") : tx("ESPERANDO", "WAITING"), "goldFont.fnt");
        rLbl->setAnchorPoint({0.f, 0.5f});
        rLbl->setScale(0.30f);
        rLbl->setColor(p.ready ? ccColor3B{130, 255, 130} : ccColor3B{255, 210, 120});
        rLbl->setPosition({40.f, 10.f});
        row->addChild(rLbl, 2);

        if (isHost && p.accountID != st.localAccountID) {
            auto* rowMenu = ViewportClippedMenu::create(m_playerViewportRef);
            rowMenu->setPosition({0.f, 0.f});
            row->addChild(rowMenu, 3);
            int64_t tid = p.accountID;
            auto* kickBtn = ui::makeButton("X", [tid]() {
                PaiDrawManager::get().kickPlayer(tid);
            }, ui::Btn::Red, 24.f, 0.55f);
            kickBtn->setPosition({w - 20.f, rowH * 0.5f});
            rowMenu->addChild(kickBtn);
        }
    }
    m_playerScroll->moveToTop();
}

void PaiDrawRoomLayer::rebuildChat() {
    if (!m_chatScroll) return;
    auto st = PaiDrawManager::get().snapshot();
    auto* content = m_chatScroll->m_contentLayer;
    content->removeAllChildrenWithCleanup(true);

    float const w = m_chatScroll->getContentSize().width;
    float const viewH = m_chatScroll->getContentSize().height;

    std::vector<CCLabelBMFont*> labels;
    float totalTextH = 6.f;
    for (auto const& m : st.roomChat) {
        std::string line = m.system ? m.text : fmt::format("{}: {}", m.senderName, m.text);
        auto* lbl = CCLabelBMFont::create(line.c_str(), "chatFont.fnt", w - 14.f, kCCTextAlignmentLeft);
        lbl->setScale(0.66f);
        lbl->setAnchorPoint({0.f, 0.f});
        if (m.correct) lbl->setColor({120, 255, 140});
        else if (m.system) lbl->setColor({255, 220, 120});
        else lbl->setColor({255, 255, 255});
        totalTextH += lbl->getScaledContentSize().height + 4.f;
        labels.push_back(lbl);
    }

    float const totalH = std::max(viewH, totalTextH);
    content->setContentSize({w, totalH});

    float curY = totalH - 4.f;
    for (auto* lbl : labels) {
        float h = lbl->getScaledContentSize().height;
        curY -= h;
        lbl->setPosition({7.f, curY});
        content->addChild(lbl);
        curY -= 4.f;
    }
    m_chatScroll->m_contentLayer->setPositionY(0.f);
}

void PaiDrawRoomLayer::onCopyCode(CCObject*) {
    auto st = PaiDrawManager::get().snapshot();
    if (st.currentRoom.code.empty()) return;
    geode::utils::clipboard::write(st.currentRoom.code);
    PaimonNotify::show(fmt::format(fmt::runtime(tx("Codigo copiado: {}", "Copied code: {}")), st.currentRoom.code), geode::NotificationIcon::Info);
}

void PaiDrawRoomLayer::onReady(CCObject*) { PaiDrawManager::get().toggleReady(); }
void PaiDrawRoomLayer::onStart(CCObject*) { PaiDrawManager::get().startGame(); }
void PaiDrawRoomLayer::onSettings(CCObject*) {
    if (auto* pop = PaiDrawCreateRoomPopup::create(true)) pop->show();
}

void PaiDrawRoomLayer::onSendChat(CCObject*) {
    if (!m_chatInput) return;
    std::string text = m_chatInput->getString();
    m_chatInput->setString("");
    PaiDrawManager::get().sendRoomChat(text);
}

void PaiDrawRoomLayer::onBack(CCObject*) {
    m_leaving = true;
    PaiDrawManager::get().leaveRoom();
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawLobbyLayer::scene()));
}

// ============================================================================
// PaiDrawResultsLayer (Native GD Podium)
// ============================================================================

PaiDrawResultsLayer* PaiDrawResultsLayer::create() {
    auto* ret = new PaiDrawResultsLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* PaiDrawResultsLayer::scene() {
    auto* sc = CCScene::create();
    if (auto* l = PaiDrawResultsLayer::create()) sc->addChild(l);
    return sc;
}

bool PaiDrawResultsLayer::init() {
    if (!CCLayer::init()) return false;
    this->setID("paidraw-results-layer"_spr);
    this->setKeypadEnabled(true);

    buildLayout();

    WeakRef<PaiDrawResultsLayer> selfRef = this;
    m_roomSub = paimon::EventBus::get().subscribe<RoomUpdatedEvent>([selfRef](RoomUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawResultsLayer*>(ref.data());
                auto st = PaiDrawManager::get().snapshot();
                if (!l->m_leaving && st.currentRoomId != 0 && st.currentRoom.phase == RoundPhase::Lobby) {
                    l->m_leaving = true;
                    CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawRoomLayer::scene()));
                    return;
                }
                l->refreshResults();
            }
        });
    });
    m_resultsSub = paimon::EventBus::get().subscribe<ResultsUpdatedEvent>([selfRef](ResultsUpdatedEvent const&) {
        Loader::get()->queueInMainThread([selfRef]() {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawResultsLayer*>(ref.data())->refreshResults();
            }
        });
    });

    paimon::achievements::AchievementService::get().claimEventAchievement("paidraw_artist", "match_finish", "results", false);
    refreshResults();
    return true;
}

void PaiDrawResultsLayer::onExit() {
    paimon::EventBus::get().unsubscribe(m_roomSub);
    paimon::EventBus::get().unsubscribe(m_resultsSub);
    m_roomSub = m_resultsSub = 0;
    CCLayer::onExit();
}

void PaiDrawResultsLayer::keyBackClicked() {
    onBackLobby(nullptr);
}

void PaiDrawResultsLayer::buildLayout() {
    auto win = CCDirector::get()->getWinSize();
    ui::decorateScene(this, {85, 50, 170}, true);

    auto* title = CCLabelBMFont::create(tx("RESULTADOS", "MATCH RESULTS"), "goldFont.fnt");
    title->setScale(0.85f);
    title->setPosition({win.width * 0.5f, win.height - 24.f});
    this->addChild(title, 5);

    m_podiumLayer = CCNode::create();
    m_podiumLayer->setContentSize({win.width, 130.f});
    m_podiumLayer->setPosition({0.f, win.height - 170.f});
    this->addChild(m_podiumLayer, 4);

    m_awardsLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_awardsLabel->setScale(0.38f);
    m_awardsLabel->setPosition({win.width * 0.5f, win.height - 176.f});
    this->addChild(m_awardsLabel, 5);

    float const tableW = std::min(430.f, win.width - 60.f);
    float const tableH = std::max(72.f, win.height - 242.f);
    auto* well = makeBrownListWell({tableW, tableH}, m_tableScroll);
    well->setPosition({win.width * 0.5f, 54.f + tableH * 0.5f});
    this->addChild(well, 4);

    auto* menu = ui::makeZeroMenu("results-menu");
    this->addChild(menu, 10);

    m_playAgainBtn = ui::makeButton(tx("Jugar de Nuevo", "Play Again"), [this]() { onPlayAgain(nullptr); }, ui::Btn::Green, 146.f, 0.76f);
    auto* backBtn = ui::makeButton(tx("Volver al Lobby", "Back to Lobby"), [this]() { onBackLobby(nullptr); }, ui::Btn::Gray, 146.f, 0.76f);
    ui::layoutButtonRow({m_playAgainBtn, backBtn}, 40.f, win.width - 40.f, 26.f, 16.f, ui::RowAlign::Center);
    menu->addChild(m_playAgainBtn);
    menu->addChild(backBtn);
}

void PaiDrawResultsLayer::refreshResults() {
    auto st = PaiDrawManager::get().snapshot();
    auto win = CCDirector::get()->getWinSize();

    if (m_playAgainBtn) {
        m_playAgainBtn->setVisible(st.currentRoomId != 0 && st.currentRoom.hostId == st.localAccountID);
    }

    auto const& lb = st.results.leaderboard;
    if (m_podiumLayer) {
        m_podiumLayer->removeAllChildrenWithCleanup(true);
        struct Slot { size_t rankIdx; float dx; float h; ccColor4B col; char const* badge; };
        Slot slots[3] = {
            {1, -92.f, 52.f, {190, 200, 215, 255}, "#2"},
            {0,   0.f, 74.f, {255, 205, 65, 255},  "#1"},
            {2,  92.f, 40.f, {210, 130, 75, 255},  "#3"},
        };
        for (auto const& s : slots) {
            if (s.rankIdx >= lb.size()) continue;
            auto const& p = lb[s.rankIdx];
            float cx = win.width * 0.5f + s.dx;

            auto* block = CCLayerColor::create(s.col, 72.f, s.h);
            block->setPosition({cx - 36.f, 8.f});
            m_podiumLayer->addChild(block, 1);

            auto* rLbl = CCLabelBMFont::create(s.badge, "goldFont.fnt");
            rLbl->setScale(0.55f);
            rLbl->setPosition({36.f, s.h * 0.5f + 6.f});
            block->addChild(rLbl);

            auto* scLbl = CCLabelBMFont::create(fmt::format("{} pts", p.score).c_str(), "bigFont.fnt");
            scLbl->setScale(0.32f);
            scLbl->setPosition({36.f, 12.f});
            block->addChild(scLbl);

            auto* av = makePlayerAvatar(p, 32.f);
            av->setPosition({cx, s.h + 28.f});
            m_podiumLayer->addChild(av, 2);

            auto* nameLbl = CCLabelBMFont::create(p.name.c_str(), "bigFont.fnt");
            nameLbl->setScale(0.34f);
            nameLbl->setPosition({cx, s.h + 50.f});
            ui::shrinkLabelToFit(nameLbl, 84.f);
            m_podiumLayer->addChild(nameLbl, 2);
        }
    }

    if (m_awardsLabel) {
        m_awardsLabel->setString(fmt::format(
            "{}: {}   |   {}: {}   |   {}: {}",
            tx("Mejor Artista", "Best Artist"), st.results.bestDrawer.empty() ? "-" : st.results.bestDrawer,
            tx("Mas Rapido", "Fastest"), st.results.fastestGuesser.empty() ? "-" : st.results.fastestGuesser,
            tx("Mas Dificil", "Hardest"), st.results.hardestWord.empty() ? "-" : st.results.hardestWord
        ).c_str());
        ui::shrinkLabelToFit(m_awardsLabel, win.width - 40.f);
    }

    if (m_tableScroll) {
        auto* content = m_tableScroll->m_contentLayer;
        content->removeAllChildrenWithCleanup(true);
        float w = m_tableScroll->getContentSize().width;
        float viewH = m_tableScroll->getContentSize().height;
        float rowH = 30.f;
        float totalH = std::max(viewH, static_cast<float>(lb.size()) * rowH);
        content->setContentSize({w, totalH});

        for (size_t i = 0; i < lb.size(); ++i) {
            auto const& p = lb[i];
            float y = totalH - (static_cast<float>(i) + 1.f) * rowH;
            auto* row = makeAlternatingRowBg(w, rowH, i);
            row->setPosition({0.f, y});
            content->addChild(row);

            auto* av = makePlayerAvatar(p, 22.f);
            av->setPosition({18.f, rowH * 0.5f});
            row->addChild(av);

            auto* lbl = CCLabelBMFont::create(fmt::format("#{}  {}", i + 1, p.name).c_str(), "bigFont.fnt");
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setScale(0.38f);
            lbl->setPosition({36.f, rowH * 0.5f});
            ui::shrinkLabelToFit(lbl, w - 120.f);
            row->addChild(lbl);

            auto* pts = CCLabelBMFont::create(fmt::format("{} pts", p.score).c_str(), "goldFont.fnt");
            pts->setAnchorPoint({1.f, 0.5f});
            pts->setScale(0.42f);
            pts->setPosition({w - 12.f, rowH * 0.5f});
            row->addChild(pts);
        }
        m_tableScroll->moveToTop();
    }
}

void PaiDrawResultsLayer::onPlayAgain(CCObject*) {
    PaiDrawManager::get().playAgain();
}

void PaiDrawResultsLayer::onBackLobby(CCObject*) {
    m_leaving = true;
    PaiDrawManager::get().leaveRoom();
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawLobbyLayer::scene()));
}

} // namespace paidraw
