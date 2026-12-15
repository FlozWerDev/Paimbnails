#include "CollabPopups.hpp"

#include "../../utils/DynamicPopupRegistry.hpp"
#include "CollabEmotes.hpp"
#include "CollabManager.hpp"
#include "CollabVoice.hpp"
#include "../user-status/services/UserStatusService.hpp"
#include "../../utils/AccountVerifier.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/PaimonDrawNode.hpp"
#include "../emotes/ui/EmoteButton.hpp"

#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJUserScore.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/utils/random.hpp>
#include <algorithm>
#include <cctype>

using namespace geode::prelude;

namespace paimon::collab {
namespace {

using paimon::loc::tx;

std::string trim(std::string value) {
    geode::utils::string::trimIP(value);
    return value;
}

std::string normRoomCode(std::string value) {
    std::string out;
    for (char c : value) {
        if (std::isalnum(static_cast<unsigned char>(c))) out.push_back(c);
    }
    return geode::utils::string::toUpper(std::move(out));
}

CCMenuItemSpriteExtra* makeButton(CCObject* target, SEL_MenuHandler selector, char const* text, char const* bg = "GJ_button_01.png", float scale = 0.7f) {
    auto* spr = ButtonSprite::create(text, "goldFont.fnt", bg, scale);
    return CCMenuItemSpriteExtra::create(spr, target, selector);
}

void showAlert(std::string const& message) {
    auto popup = PopupManager::get().alert("Collab Editor", message);
    popup.setPriority(true);
    popup.showQueue();
}

std::string randomRoomCode() {
    auto code = geode::utils::random::generateString(12, "0123456789ABCDEFGHJKMNPQRSTVWXYZ");
    std::string out = "PAIM-";
    for (size_t i = 0; i < code.size(); ++i) {
        if (i > 0 && i % 4 == 0) out.push_back('-');
        out.push_back(code[i]);
    }
    return out;
}

CCScale9Sprite* makeCard(float width, float height, GLubyte opacity = 82) {
    auto* card = CCScale9Sprite::create("square02b_001.png");
    card->setContentSize({width, height});
    card->setColor({8, 10, 18});
    card->setOpacity(opacity);
    return card;
}

CCLabelBMFont* makeCaption(char const* text) {
    auto* label = CCLabelBMFont::create(text, "goldFont.fnt");
    label->setScale(0.45f);
    return label;
}

CCLabelBMFont* makeHint(char const* text) {
    auto* label = CCLabelBMFont::create(text, "chatFont.fnt");
    label->setScale(0.45f);
    label->setColor({165, 170, 185});
    return label;
}

void collectRGBANodes(CCNode* root, std::vector<std::pair<CCNode*, GLubyte>>& out) {
    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(root)) {
        out.emplace_back(root, rgba->getOpacity());
    }
    for (auto* child : CCArrayExt<CCNode*>(root->getChildren())) collectRGBANodes(child, out);
}

void fadeInTree(CCNode* root, float duration) {
    std::vector<std::pair<CCNode*, GLubyte>> nodes;
    collectRGBANodes(root, nodes);
    for (auto& [node, target] : nodes) {
        auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node);
        if (!rgba) continue;
        rgba->setOpacity(0);
        node->runAction(CCFadeTo::create(duration, target));
    }
}

void fadeOutTree(CCNode* root, float duration) {
    if (typeinfo_cast<CCRGBAProtocol*>(root)) {
        root->stopAllActions();
        root->runAction(CCFadeTo::create(duration, 0));
    }
    for (auto* child : CCArrayExt<CCNode*>(root->getChildren())) fadeOutTree(child, duration);
}

void disableMenusIn(CCNode* root) {
    if (auto* menu = typeinfo_cast<CCMenu*>(root)) menu->setEnabled(false);
    for (auto* child : CCArrayExt<CCNode*>(root->getChildren())) disableMenusIn(child);
}

IconType peerIconType(int rawType) {
    switch (rawType) {
        case static_cast<int>(IconType::Cube): return IconType::Cube;
        case static_cast<int>(IconType::Ship): return IconType::Ship;
        case static_cast<int>(IconType::Ball): return IconType::Ball;
        case static_cast<int>(IconType::Ufo): return IconType::Ufo;
        case static_cast<int>(IconType::Wave): return IconType::Wave;
        case static_cast<int>(IconType::Robot): return IconType::Robot;
        case static_cast<int>(IconType::Spider): return IconType::Spider;
        case static_cast<int>(IconType::Swing): return IconType::Swing;
        case static_cast<int>(IconType::Jetpack): return IconType::Jetpack;
        default: return IconType::Cube;
    }
}

std::string peerSignature(std::vector<PeerInfo> const& peers,
                          std::unordered_map<int, PeerCamera> const& cams) {
    std::string signature;
    signature.reserve(peers.size() * 56);
    for (auto const& peer : peers) {
        auto const& a = peer.appearance;
        auto camIt = cams.find(peer.clientId);
        int layer = camIt != cams.end() ? camIt->second.layer : -1;
        bool pt = camIt != cams.end() && camIt->second.playtesting;
        signature += fmt::format(
            "{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{};",
            peer.clientId, peer.isHost, peer.username, a.accountID, a.iconID,
            a.iconType, a.color1, a.color2, a.glowColor, a.glowEnabled, a.hasIcon,
            layer, pt
        );
    }
    return signature;
}

CCNode* makePeerAvatar(PeerInfo const& peer, ccColor3B fallbackColor, float kSize = 34.f) {
    auto* root = CCNode::create();
    root->setContentSize({kSize, kSize});
    root->setAnchorPoint({0.5f, 0.5f});

    int iconID = peer.appearance.hasIcon ? std::max(1, peer.appearance.iconID) : 1;
    if (auto* player = SimplePlayer::create(iconID)) {
        IconType type = peer.appearance.hasIcon ? peerIconType(peer.appearance.iconType) : IconType::Cube;
        if (type != IconType::Cube) player->updatePlayerFrame(iconID, type);

        ccColor3B primary = fallbackColor;
        ccColor3B secondary = {35, 38, 52};
        if (peer.appearance.hasIcon) {
            if (auto* gm = GameManager::get()) {
                primary = gm->colorForIdx(std::clamp(peer.appearance.color1, 0, 1000));
                secondary = gm->colorForIdx(std::clamp(peer.appearance.color2, 0, 1000));
                if (peer.appearance.glowEnabled) {
                    player->setGlowOutline(gm->colorForIdx(std::clamp(peer.appearance.glowColor, 0, 1000)));
                } else {
                    player->disableGlowOutline();
                }
            }
        } else {
            player->disableGlowOutline();
        }
        player->setColor(primary);
        player->setSecondColor(secondary);

        float maxDim = std::max(player->getContentSize().width, player->getContentSize().height);
        if (maxDim > 0.f) player->setScale((kSize - 8.f) / maxDim);
        player->setPosition({kSize / 2.f, kSize / 2.f});
        root->addChild(player, 1);
    }

    return root;
}

std::string formatBytes(size_t bytes) {
    if (bytes >= 1024 * 1024) {
        return fmt::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    if (bytes >= 1024) {
        return fmt::format("{:.0f} KB", static_cast<double>(bytes) / 1024.0);
    }
    return fmt::format("{} B", bytes);
}

} // namespace

std::string defaultDisplayName() {
    std::string fromSetting = trim(Mod::get()->getSettingValue<std::string>("collab-username"));
    if (!fromSetting.empty()) return fromSetting;
    if (auto* gm = GameManager::get()) {
        std::string name = gm->m_playerName;
        if (!name.empty()) return name;
    }
    return "editor";
}

void closeSessionPopups() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    std::vector<Ref<FLAlertLayer>> victims;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (!child) continue;
        if (child->getID() == "collab-room"_spr) {
            if (auto* alert = typeinfo_cast<FLAlertLayer*>(child)) victims.emplace_back(alert);
        }
    }
    for (auto const& alert : victims) alert->keyBackClicked();
}


CollabRoomPopup* CollabRoomPopup::create(GJGameLevel* hostLevel) {
    auto* ret = new CollabRoomPopup();
    if (ret && ret->init(hostLevel)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CollabRoomPopup::init(GJGameLevel* hostLevel) {
    if (!PaimonPopup::init(366.f, 240.f)) return false;
    m_hostLevel = hostLevel;
    paimon::markDynamicPopup(this);
    setID("collab-room"_spr);
    setTitle("Collab Editor");
    addInfoButton("Collab Editor",
        tx("Edita niveles en tiempo real con tus amigos.\n"
           "<cg>Crear sala</c> genera un codigo que compartes; <cy>Unirse</c> pide el "
           "codigo del host.\nEl host controla los <co>permisos</c>, bloqueos y layers.",
           "Edit levels in real time with your friends.\n"
           "<cg>Create room</c> generates a code to share; <cy>Join</c> asks for the "
           "host's code.\nThe host controls <co>permissions</c>, locks, and layers."));

    m_content = CCNode::create();
    m_content->setContentSize(m_mainLayer->getContentSize());
    m_content->setAnchorPoint({0.5f, 0.5f});
    m_mainLayer->addChildAtPosition(m_content, Anchor::Center);

    auto& mgr = CollabManager::get();
    m_createCode = (mgr.connected() && mgr.isHost()) ? mgr.roomCode() : randomRoomCode();
    m_recentRooms = CollabManager::recentRooms();

    rebuild();
    this->schedule(schedule_selector(CollabRoomPopup::refresh), 0.25f);
    return true;
}

void CollabRoomPopup::captureInputs() {
    if (m_codeInput) m_joinCode = trim(std::string(m_codeInput->getString()));
}

void CollabRoomPopup::rebuild() {
    captureInputs();
    m_content->removeAllChildrenWithCleanup(true);
    m_setupPanel = nullptr;
    m_createTabSpr = nullptr;
    m_joinTabSpr = nullptr;
    m_codeInput = nullptr;
    m_codeLabel = nullptr;
    m_statusLabel = nullptr;
    m_statsLabel = nullptr;
    m_peersLabel = nullptr;
    m_connDot = nullptr;

    switch (CollabManager::get().state()) {
        case ConnState::Connected:
            m_view = View::Connected;
            buildConnectedView();
            break;
        case ConnState::Connecting:
            m_view = View::Connecting;
            buildConnectingView();
            break;
        default:
            m_view = View::Setup;
            buildSetupView();
            break;
    }
}

void CollabRoomPopup::scheduleRebuild() {
    Ref<CollabRoomPopup> self = this;
    queueInMainThread([self]() {
        if (self->getParent()) self->rebuild();
    });
}

void CollabRoomPopup::buildSetupView() {
    auto* tabs = CCMenu::create();
    m_createTabSpr = ButtonSprite::create(tx("Crear sala", "Create room"), 96, true, "bigFont.fnt",
        m_joinTab ? "GJ_button_04.png" : "GJ_button_01.png", 18.f, 0.45f);
    m_joinTabSpr = ButtonSprite::create(tx("Unirse", "Join"), 72, true, "bigFont.fnt",
        m_joinTab ? "GJ_button_01.png" : "GJ_button_04.png", 18.f, 0.45f);
    tabs->addChild(CCMenuItemSpriteExtra::create(m_createTabSpr, this, menu_selector(CollabRoomPopup::onTabCreate)));
    tabs->addChild(CCMenuItemSpriteExtra::create(m_joinTabSpr, this, menu_selector(CollabRoomPopup::onTabJoin)));
    tabs->setLayout(RowLayout::create()->setGap(8.f)->setDefaultScaleLimits(0.5f, 1.f));
    tabs->updateLayout();
    m_content->addChildAtPosition(tabs, Anchor::Top, {0.f, -44.f});

    m_setupPanel = buildSetupPanel();
    m_content->addChildAtPosition(m_setupPanel, Anchor::Center);
}

CCNode* CollabRoomPopup::buildSetupPanel() {
    auto* panel = CCNode::create();
    panel->setContentSize(m_content->getContentSize());
    panel->setAnchorPoint({0.5f, 0.5f});

    panel->addChildAtPosition(makeCard(330.f, 114.f), Anchor::Center, {0.f, -2.f});

    if (!m_joinTab) {
        panel->addChildAtPosition(makeCaption(tx("Codigo de tu sala", "Your room code")), Anchor::Center, {0.f, 40.f});

        m_codeLabel = CCLabelBMFont::create(m_createCode.c_str(), "bigFont.fnt");
        m_codeLabel->setScale(0.62f);
        m_codeLabel->setColor({255, 210, 90});
        panel->addChildAtPosition(m_codeLabel, Anchor::Center, {0.f, 16.f});

        auto* codeMenu = CCMenu::create();
        codeMenu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onGenerate), tx("Nuevo", "New"), "GJ_button_05.png", 0.42f));
        codeMenu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onCopy), tx("Copiar", "Copy"), "GJ_button_02.png", 0.42f));
        codeMenu->setLayout(RowLayout::create()->setGap(8.f));
        codeMenu->updateLayout();
        panel->addChildAtPosition(codeMenu, Anchor::Center, {0.f, -14.f});

        auto* hint = makeHint(tx("Comparte este codigo con tus amigos o invitalos dentro de la sala",
                                 "Share this code with friends or invite them inside the room"));
        hint->limitLabelWidth(308.f, 0.42f, 0.2f);
        panel->addChildAtPosition(hint, Anchor::Center, {0.f, -42.f});
    } else {
        panel->addChildAtPosition(makeCaption(tx("Codigo del host", "Host code")), Anchor::Center, {0.f, 40.f});

        m_codeInput = TextInput::create(200.f, "PAIM-XXXX-XXXX-XXXX", "bigFont.fnt");
        m_codeInput->setFilter("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789- ");
        m_codeInput->setMaxCharCount(24);
        m_codeInput->setString(m_joinCode);
        m_codeInput->setScale(0.82f);
        m_codeInput->setEnterCallback([this](std::string const&) {
            this->onAction(nullptr);
        });
        panel->addChildAtPosition(m_codeInput, Anchor::Center, {-38.f, 14.f});

        auto* pasteMenu = CCMenu::create();
        pasteMenu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onPaste), tx("Pegar", "Paste"), "GJ_button_05.png", 0.42f));
        pasteMenu->setLayout(RowLayout::create());
        pasteMenu->updateLayout();
        panel->addChildAtPosition(pasteMenu, Anchor::Center, {94.f, 14.f});

        if (!m_recentRooms.empty()) {
            auto* recLbl = makeHint(tx("Recientes:", "Recent:"));
            recLbl->setScale(0.38f);
            panel->addChildAtPosition(recLbl, Anchor::Center, {-124.f, -18.f});

            auto* recMenu = CCMenu::create();
            size_t shown = std::min<size_t>(m_recentRooms.size(), 3);
            for (size_t i = 0; i < shown; ++i) {
                std::string shortCode = m_recentRooms[i].size() > 10
                    ? m_recentRooms[i].substr(0, 10) + ".."
                    : m_recentRooms[i];
                auto* btn = makeButton(this, menu_selector(CollabRoomPopup::onRecentRoom),
                                       shortCode.c_str(), "GJ_button_04.png", 0.34f);
                btn->setTag(static_cast<int>(i));
                recMenu->addChild(btn);
            }
            recMenu->setLayout(RowLayout::create()->setGap(4.f));
            recMenu->updateLayout();
            panel->addChildAtPosition(recMenu, Anchor::Center, {24.f, -18.f});
        }

        auto* hint = makeHint(tx("Pega el codigo que te compartio el host de la sala",
                                 "Paste the code shared by the room host"));
        hint->limitLabelWidth(308.f, 0.42f, 0.2f);
        panel->addChildAtPosition(hint, Anchor::Center, {0.f, -44.f});
    }

    auto* actionMenu = CCMenu::create();
    auto* actionSpr = ButtonSprite::create(
        m_joinTab ? tx("Unirse a la sala", "Join room") : tx("Crear la sala", "Create room"),
        "goldFont.fnt", m_joinTab ? "GJ_button_02.png" : "GJ_button_01.png", 0.9f);
    actionSpr->setScale(0.76f);
    actionMenu->addChild(CCMenuItemSpriteExtra::create(actionSpr, this, menu_selector(CollabRoomPopup::onAction)));
    actionMenu->setLayout(RowLayout::create());
    actionMenu->updateLayout();
    panel->addChildAtPosition(actionMenu, Anchor::Bottom, {0.f, 28.f});

    return panel;
}

void CollabRoomPopup::buildConnectingView() {
    auto* spinner = LoadingSpinner::create(46.f);
    m_content->addChildAtPosition(spinner, Anchor::Center, {0.f, 30.f});

    m_statusLabel = CCLabelBMFont::create(CollabManager::get().status().c_str(), "chatFont.fnt");
    m_statusLabel->setScale(0.55f);
    m_statusLabel->limitLabelWidth(320.f, 0.55f, 0.2f);
    m_content->addChildAtPosition(m_statusLabel, Anchor::Center, {0.f, -18.f});

    auto* menu = CCMenu::create();
    menu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onCancel), tx("Cancelar", "Cancel"), "GJ_button_06.png", 0.6f));
    menu->setLayout(RowLayout::create());
    menu->updateLayout();
    m_content->addChildAtPosition(menu, Anchor::Bottom, {0.f, 30.f});
}

void CollabRoomPopup::buildConnectedView() {
    auto& mgr = CollabManager::get();

    auto* header = CCLabelBMFont::create(
        mgr.isHost() ? tx("Sala activa (eres el host)", "Active room (you are host)")
                     : tx("Conectado a la sala", "Connected to room"),
        "goldFont.fnt");
    header->setScale(0.5f);
    header->setColor({120, 255, 140});
    m_content->addChildAtPosition(header, Anchor::Top, {8.f, -42.f});

    m_connDot = CCDrawNode::create();
    m_connDot->drawDot({0.f, 0.f}, 4.5f, ccColor4F{0.35f, 0.95f, 0.45f, 1.f});
    float halfHeader = header->getContentSize().width * header->getScale() / 2.f;
    m_content->addChildAtPosition(m_connDot, Anchor::Top, {8.f - halfHeader - 10.f, -42.f});

    m_content->addChildAtPosition(makeCard(332.f, 118.f), Anchor::Center, {0.f, 0.f});

    m_content->addChildAtPosition(makeCaption(tx("Codigo de la sala", "Room code")), Anchor::Center, {-78.f, 44.f});

    m_codeLabel = CCLabelBMFont::create(mgr.roomCode().c_str(), "bigFont.fnt");
    m_codeLabel->setScale(0.52f);
    m_codeLabel->setColor({255, 210, 90});
    m_content->addChildAtPosition(m_codeLabel, Anchor::Center, {-62.f, 22.f});

    auto* topRightMenu = CCMenu::create();
    topRightMenu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onCopy), tx("Copiar", "Copy"), "GJ_button_02.png", 0.4f));
    topRightMenu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onResync), "Resync", "GJ_button_05.png", 0.4f));
    topRightMenu->setLayout(RowLayout::create()->setGap(5.f));
    topRightMenu->updateLayout();
    m_content->addChildAtPosition(topRightMenu, Anchor::Center, {92.f, 28.f});

    m_statsLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statsLabel->setScale(0.45f);
    m_statsLabel->setColor({130, 220, 255});
    m_content->addChildAtPosition(m_statsLabel, Anchor::Center, {0.f, -4.f});

    m_peersLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_peersLabel->setScale(0.46f);
    m_content->addChildAtPosition(m_peersLabel, Anchor::Center, {0.f, -24.f});

    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statusLabel->setScale(0.42f);
    m_statusLabel->setColor({165, 170, 185});
    m_content->addChildAtPosition(m_statusLabel, Anchor::Center, {0.f, -42.f});

    auto* menu = CCMenu::create();
    menu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onPeers), tx("Editores", "Editors"), "GJ_button_05.png", 0.5f));
    if (mgr.isHost()) {
        menu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onInvite), tx("Invitar", "Invite"), "GJ_button_01.png", 0.5f));
        menu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onHostOptions), tx("Permisos", "Permissions"), "GJ_button_04.png", 0.5f));
    }
    menu->addChild(makeButton(this, menu_selector(CollabRoomPopup::onLeave),
        mgr.isHost() ? tx("Cerrar sala", "Close room") : tx("Salir", "Leave"), "GJ_button_06.png", 0.5f));
    menu->setLayout(RowLayout::create()->setGap(6.f));
    menu->updateLayout();
    m_content->addChildAtPosition(menu, Anchor::Bottom, {0.f, 28.f});

    refresh();
}

void CollabRoomPopup::refresh(float) {
    auto& mgr = CollabManager::get();

    View want = View::Setup;
    if (mgr.state() == ConnState::Connected) want = View::Connected;
    else if (mgr.state() == ConnState::Connecting) want = View::Connecting;
    if (want != m_view) {
        rebuild();
        return;
    }

    if (m_view == View::Connecting && m_statusLabel) {
        m_statusLabel->setString(mgr.status().c_str());
        m_statusLabel->limitLabelWidth(320.f, 0.55f, 0.2f);
    }

    if (m_view == View::Connected) {
        auto st = mgr.stats();
        if (m_connDot) {
            m_connDot->clear();
            ccColor4F col = {0.35f, 0.95f, 0.45f, 1.f};
            if (st.rttMs >= 280) col = {0.95f, 0.34f, 0.34f, 1.f};
            else if (st.rttMs >= 120) col = {0.98f, 0.80f, 0.25f, 1.f};
            m_connDot->drawDot({0.f, 0.f}, 4.5f, col);
        }
        if (m_statsLabel) {
            std::string rttStr = st.rttMs >= 0 ? fmt::format("{} ms", st.rttMs) : "...";
            std::string memStr = st.serverBytes > 0 ? formatBytes(st.serverBytes) : "-";
            std::string summary = fmt::format(
                fmt::runtime(tx("Ping: {}  |  Objetos: {} (srv: {})  |  Mem: {}  |  Ops +{}/-{}",
                                "Ping: {}  |  Objects: {} (srv: {})  |  Mem: {}  |  Ops +{}/-{}")),
                rttStr, mgr.localObjectCount(), st.serverObjects, memStr, st.opsSent, st.opsRecv
            );
            m_statsLabel->setString(summary.c_str());
            m_statsLabel->limitLabelWidth(314.f, 0.45f, 0.2f);
        }
        if (m_peersLabel) {
            std::string names;
            auto peers = mgr.peers();
            for (auto const& peer : peers) {
                if (!names.empty()) names += ",  ";
                names += peer.username;
                if (peer.clientId == mgr.clientId()) names += tx(" (tu)", " (you)");
                else if (peer.isHost) names += " (host)";
            }
            std::string flags;
            if (mgr.isViewOnly()) flags += tx(" [solo lectura]", " [view only]");
            if (mgr.permissions().locked) flags += tx(" [bloqueada]", " [locked]");
            if (mgr.permissions().strictLayers) flags += " [layers]";
            m_peersLabel->setString(fmt::format(
                fmt::runtime(tx("Editores ({}): {}{}", "Editors ({}): {}{}")),
                peers.size(), names, flags).c_str());
            m_peersLabel->limitLabelWidth(312.f, 0.46f, 0.2f);
        }
        if (m_statusLabel) {
            m_statusLabel->setString(mgr.status().c_str());
            m_statusLabel->limitLabelWidth(312.f, 0.42f, 0.2f);
        }
    }
}

void CollabRoomPopup::onTabCreate(CCObject*) { switchSetupTab(false); }
void CollabRoomPopup::onTabJoin(CCObject*) { switchSetupTab(true); }

void CollabRoomPopup::switchSetupTab(bool join) {
    if (m_joinTab == join) return;
    captureInputs();
    m_joinTab = join;

    if (m_view != View::Setup || !m_setupPanel) {
        scheduleRebuild();
        return;
    }

    auto* selected = join ? m_joinTabSpr : m_createTabSpr;
    auto* deselected = join ? m_createTabSpr : m_joinTabSpr;
    if (selected) {
        selected->updateBGImage("GJ_button_01.png");
        selected->stopAllActions();
        selected->runAction(CCSequence::create(
            CCEaseSineOut::create(CCScaleTo::create(0.08f, 1.13f)),
            CCEaseSineIn::create(CCScaleTo::create(0.12f, 1.0f)),
            nullptr));
    }
    if (deselected) {
        deselected->updateBGImage("GJ_button_04.png");
        deselected->stopAllActions();
        deselected->setScale(1.0f);
    }

    float dir = join ? 1.f : -1.f;
    constexpr float kSlide = 46.f;
    constexpr float kDur = 0.2f;

    auto* oldPanel = m_setupPanel;
    m_codeInput = nullptr;
    m_codeLabel = nullptr;

    disableMenusIn(oldPanel);
    oldPanel->stopAllActions();
    fadeOutTree(oldPanel, kDur * 0.75f);
    oldPanel->runAction(CCSequence::create(
        CCEaseSineIn::create(CCMoveBy::create(kDur * 0.75f, {-dir * kSlide, 0.f})),
        CCRemoveSelf::create(),
        nullptr));

    m_setupPanel = buildSetupPanel();
    m_content->addChildAtPosition(m_setupPanel, Anchor::Center, {dir * kSlide, 0.f});
    fadeInTree(m_setupPanel, kDur);
    m_setupPanel->runAction(CCEaseSineOut::create(CCMoveBy::create(kDur, {-dir * kSlide, 0.f})));
}

void CollabRoomPopup::onGenerate(CCObject*) {
    m_createCode = randomRoomCode();
    if (m_codeLabel) m_codeLabel->setString(m_createCode.c_str());
}

void CollabRoomPopup::onCopy(CCObject*) {
    auto& mgr = CollabManager::get();
    std::string code = mgr.connected() ? mgr.roomCode() : m_createCode;
    if (code.empty()) return;
    geode::utils::clipboard::write(code);
    Notification::create(tx("Codigo copiado", "Code copied"), NotificationIcon::Success)->show();
}

void CollabRoomPopup::onPaste(CCObject*) {
    std::string clip = trim(geode::utils::clipboard::read());
    if (clip.empty() || clip.size() > 64 || normRoomCode(clip).empty()) {
        Notification::create(tx("No hay un codigo en el portapapeles", "No code in clipboard"), NotificationIcon::Warning)->show();
        return;
    }
    m_joinCode = clip;
    if (m_codeInput) m_codeInput->setString(clip);
}

void CollabRoomPopup::onRecentRoom(CCObject* sender) {
    int idx = sender ? sender->getTag() : -1;
    if (idx < 0 || static_cast<size_t>(idx) >= m_recentRooms.size()) return;
    m_joinCode = m_recentRooms[static_cast<size_t>(idx)];
    if (m_codeInput) m_codeInput->setString(m_joinCode);
}

void CollabRoomPopup::onAction(CCObject*) {
    captureInputs();
    std::string name = defaultDisplayName();

    if (m_joinTab) {
        std::string room = normRoomCode(m_joinCode);
        if (room.empty()) {
            showAlert(tx("Pega el codigo de la sala que te compartio el host.",
                         "Paste the room code shared by the host."));
            return;
        }
        CollabManager::get().connect(room, name, ConnectMode::Join);
    } else {
        std::string room = normRoomCode(m_createCode);
        if (room.empty()) {
            m_createCode = randomRoomCode();
            room = normRoomCode(m_createCode);
        }
        CollabManager::get().connect(room, name, ConnectMode::Create, m_hostLevel);
    }
    scheduleRebuild();
}

void CollabRoomPopup::onCancel(CCObject*) {
    CollabManager::get().disconnect();
    scheduleRebuild();
}

void CollabRoomPopup::onLeave(CCObject*) {
    auto& mgr = CollabManager::get();
    if (mgr.isHost() && mgr.connected()) {
        mgr.closeRoom();
    } else {
        mgr.disconnect();
    }
    scheduleRebuild();
}

void CollabRoomPopup::onResync(CCObject*) {
    auto& mgr = CollabManager::get();
    if (!mgr.connected()) return;
    if (!mgr.editor()) {
        showAlert(tx("Entra al editor de la sala para resincronizar objetos.",
                     "Enter the room editor to resync objects."));
        return;
    }
    mgr.manualResync();
    Notification::create(tx("Resincronizacion iniciada", "Resync started"), NotificationIcon::Info)->show();
}

void CollabRoomPopup::onHostOptions(CCObject*) {
    if (!CollabManager::get().isHost()) return;
    if (auto* popup = HostOptionsPopup::create()) popup->show();
}

void CollabRoomPopup::onInvite(CCObject*) {
    auto& mgr = CollabManager::get();
    if (!mgr.connected() || !mgr.isHost()) {
        showAlert(tx("Crea una sala como host para poder invitar.",
                     "Create a room as host to invite players."));
        return;
    }
    if (auto* popup = CollabInvitePopup::create()) popup->show();
}

void CollabRoomPopup::onPeers(CCObject*) {
    if (!CollabManager::get().connected()) return;
    if (auto* popup = CollabPeersPopup::create()) popup->show();
}


HostOptionsPopup* HostOptionsPopup::create() {
    auto* ret = new HostOptionsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool HostOptionsPopup::init() {
    constexpr float kPopupW = 316.f, kPopupH = 314.f;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    setTitle(tx("Permisos de la sala", "Room permissions"));
    addInfoButton(tx("Permisos de la sala", "Room permissions"),
        tx("Define que pueden hacer los demas editores. Los cambios se sincronizan en vivo.\n"
           "<cy>Solo lectura</c>: los peers ven pero no editan.\n"
           "<cg>Bloquear sala</c>: impide nuevos ingresos.\n"
           "<co>Layers exclusivas</c>: cada editor reclama las capas que toca.",
           "Control what other editors can do. Changes sync live.\n"
           "<cy>View only</c>: peers can watch but not edit.\n"
           "<cg>Lock room</c>: blocks new joins.\n"
           "<co>Exclusive layers</c>: each editor claims the layers they touch."));
    m_permissions = CollabManager::get().permissions();

    auto* hint = makeHint(tx("Que pueden hacer los demas editores", "What other editors can do"));
    m_mainLayer->addChildAtPosition(hint, Anchor::Top, {0.f, -34.f});

    m_mainLayer->addChildAtPosition(makeCard(284.f, 186.f), Anchor::Center, {0.f, 12.f});

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setContentSize(m_mainLayer->getContentSize());
    m_mainLayer->addChild(menu);

    auto addRow = [&](float yOff, char const* text, bool HostPermissions::*field) {
        auto* label = CCLabelBMFont::create(text, "chatFont.fnt");
        label->setScale(0.44f);
        label->setAnchorPoint({0.f, 0.5f});
        label->limitLabelWidth(174.f, 0.44f, 0.28f);
        m_mainLayer->addChildAtPosition(label, Anchor::Center, {-126.f, yOff});

        auto* toggle = CCMenuItemExt::createTogglerWithStandardSprites(
            0.54f,
            [this, field](CCMenuItemToggler* tog) {
                togglePermission(field, !tog->isToggled());
            }
        );
        if (!toggle) return;
        toggle->toggle(m_permissions.*field);
        auto size = m_mainLayer->getContentSize();
        toggle->setPosition({size.width / 2.f + 106.f, size.height / 2.f + yOff});
        menu->addChild(toggle);
    };

    addRow(82.f,  tx("Solo lectura (viewers)", "View only (viewers)"),           &HostPermissions::viewOnly);
    addRow(58.f,  tx("Bloquear sala (sin ingresos)", "Lock room (no joins)"),    &HostPermissions::locked);
    addRow(34.f,  tx("Layers exclusivas", "Exclusive layers"),                   &HostPermissions::strictLayers);
    addRow(10.f,  tx("Musica / cancion", "Music / song"),                        &HostPermissions::allowSong);
    addRow(-14.f, tx("Colores de canales", "Channel colors"),                    &HostPermissions::allowColors);
    addRow(-38.f, tx("Ajustes del nivel (mode/BG)", "Level settings (mode/BG)"), &HostPermissions::allowLevelSettings);
    addRow(-62.f, tx("Abrir Options del editor", "Open editor Options"),         &HostPermissions::allowOptions);

    auto* relBtn = makeButton(this, menu_selector(HostOptionsPopup::onReleaseLayers),
                              tx("Liberar todas las layers", "Release all layers"), "GJ_button_05.png", 0.46f);
    relBtn->setPosition({kPopupW / 2.f, 44.f});
    menu->addChild(relBtn);

    auto* note = makeHint(tx("Los cambios se aplican al instante en toda la sala.",
                             "Changes apply immediately to the whole room."));
    note->setScale(0.4f);
    m_mainLayer->addChildAtPosition(note, Anchor::Bottom, {0.f, 16.f});
    return true;
}

void HostOptionsPopup::togglePermission(bool HostPermissions::*field, bool on) {
    m_permissions.*field = on;
    CollabManager::get().setHostPermissions(m_permissions);
}

void HostOptionsPopup::onReleaseLayers(CCObject*) {
    CollabManager::get().releaseLayers(-1);
    Notification::create(tx("Capas liberadas para toda la sala", "Layers released for the whole room"), NotificationIcon::Success)->show();
}


CollabPeersPopup* CollabPeersPopup::create() {
    auto* ret = new CollabPeersPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CollabPeersPopup::init() {
    if (!PaimonPopup::init(386.f, 286.f)) return false;
    paimon::markDynamicPopup(this);
    setTitle(tx("Editores en la sala", "Editors in room"));
    addInfoButton(tx("Editores en la sala", "Editors in room"),
        tx("Lista de quien esta conectado. Toca un nombre para abrir su perfil de GD.\n"
           "Usa <cg>Ir</c> para saltar a su camara o <cy>Seguir</c> para seguirlo en vivo.",
           "List of connected editors. Tap a name to open their GD profile.\n"
           "Use <cg>Go</c> to jump to their camera or <cy>Follow</c> to follow live."));

    constexpr float kScrollW = 346.f, kScrollH = 180.f;
    constexpr float kScrollX = 20.f, kScrollY = 44.f;

    m_mainLayer->addChildAtPosition(makeCard(kScrollW + 8.f, kScrollH + 8.f),
        Anchor::Center, {0.f, -8.f});

    m_scroll = ScrollLayer::create({kScrollW, kScrollH});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({kScrollX, kScrollY});
    m_mainLayer->addChild(m_scroll);

    m_info = CCLabelBMFont::create("", "chatFont.fnt");
    m_info->setScale(0.5f);
    m_info->setColor({160, 160, 175});
    m_info->setPosition({kScrollX + kScrollW / 2.f, kScrollY + kScrollH / 2.f});
    m_mainLayer->addChild(m_info, 2);

    auto* header = makeHint(tx("Toca un nombre para ver su perfil  |  Ir / Seguir camara",
                               "Tap a name to view profile  |  Go / Follow camera"));
    header->setScale(0.45f);
    m_mainLayer->addChildAtPosition(header, Anchor::Top, {0.f, -38.f});

    auto* hint = makeHint(CollabManager::get().isHost()
        ? tx("Host: puedes expulsar editores o seguir su camara",
             "Host: you can kick editors or follow their camera")
        : (CollabManager::get().isViewOnly()
            ? tx("Estas en solo lectura - tus edits no se comparten",
                 "You are in view-only - your edits are not shared")
            : tx("Lista en vivo de colaboradores",
                 "Live list of collaborators")));
    m_mainLayer->addChildAtPosition(hint, Anchor::Bottom, {0.f, 16.f});

    rebuildList();
    schedule(schedule_selector(CollabPeersPopup::refresh), 0.4f);
    return true;
}

void CollabPeersPopup::refresh(float) {
    auto& mgr = CollabManager::get();
    if (!mgr.connected()) {
        onClose(nullptr);
        return;
    }
    auto sig = peerSignature(mgr.peers(), mgr.peerCameras());
    if (sig != m_lastPeerSignature || mgr.followClientId() != m_lastFollowId) {
        rebuildList();
    }
}

void CollabPeersPopup::rebuildList() {
    if (!m_scroll) return;
    m_scroll->m_contentLayer->removeAllChildren();

    auto& mgr = CollabManager::get();
    auto peers = mgr.peers();
    auto const& cams = mgr.peerCameras();

    std::sort(peers.begin(), peers.end(), [](PeerInfo const& a, PeerInfo const& b) {
        if (a.isHost != b.isHost) return a.isHost > b.isHost;
        return a.clientId < b.clientId;
    });
    m_lastPeerSignature = peerSignature(peers, cams);
    m_lastFollowId = mgr.followClientId();

    if (peers.empty()) {
        if (m_info) {
            m_info->setString(tx("Nadie en la sala", "Nobody in room"));
            m_info->setVisible(true);
        }
        m_scroll->m_contentLayer->setContentSize(m_scroll->getContentSize());
        return;
    }
    if (m_info) m_info->setVisible(false);

    constexpr float kWidth = 346.f;
    constexpr float kRowH = 54.f;
    constexpr float kPad = 5.f;
    float total = static_cast<float>(peers.size()) * (kRowH + kPad) + kPad;
    float viewH = m_scroll->getContentSize().height;
    float contentH = std::max(total, viewH);
    m_scroll->m_contentLayer->setContentSize({kWidth, contentH});

    float y = contentH - kPad - kRowH;
    for (auto const& peer : peers) {
        bool isSelf = peer.clientId == mgr.clientId();
        bool isFollowing = mgr.followClientId() == peer.clientId;
        auto camIt = cams.find(peer.clientId);
        bool hasLoc = !isSelf && (camIt != cams.end() || mgr.peerSelections().count(peer.clientId) || mgr.peerWorkZones().count(peer.clientId));

        PeerInfo shown = peer;
        if (isSelf) shown.appearance = CollabManager::localAppearance();

        auto color = peerColor(peer.clientId);

        auto* row = CCNode::create();
        row->setContentSize({kWidth, kRowH});
        row->setAnchorPoint({0.f, 0.f});
        row->setPosition({0.f, y});

        CCSize cellSize = {kWidth - 8.f, kRowH - 4.f};
        auto* bg = CCScale9Sprite::create("square02b_001.png");
        bg->setContentSize(cellSize);
        bg->setColor({18, 20, 29});
        bg->setOpacity(215);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setPosition({4.f, 2.f});
        row->addChild(bg);

        auto* glowMask = CCScale9Sprite::create("square02b_001.png");
        glowMask->setContentSize(cellSize);
        glowMask->setAnchorPoint({0.f, 0.f});
        glowMask->setPosition({0.f, 0.f});

        auto* glowClip = CCClippingNode::create(glowMask);
        glowClip->setAlphaThreshold(0.05f);
        glowClip->setContentSize(cellSize);
        glowClip->setPosition({4.f, 2.f});

        auto* glow = CCLayerGradient::create(
            {color.r, color.g, color.b, 90},
            {color.r, color.g, color.b, 0},
            {1.f, 0.f}
        );
        glow->setContentSize({150.f, kRowH - 4.f});
        glowClip->addChild(glow);
        row->addChild(glowClip, 1);

        bool canKick = mgr.isHost() && !peer.isHost && !isSelf;
        float rightControlsW = isSelf ? 0.f : (canKick ? 148.f : 94.f);
        float identityW = kWidth - 10.f - rightControlsW;

        auto* identity = CCNode::create();
        identity->setContentSize({identityW, kRowH});
        identity->setAnchorPoint({0.f, 0.f});
        identity->setPosition({4.f, 0.f});

        if (auto* avatar = makePeerAvatar(shown, color, 30.f)) {
            avatar->setPosition({24.f, kRowH / 2.f});
            identity->addChild(avatar);
        }

        std::string label = peer.username.empty() ? fmt::format("Editor #{}", peer.clientId) : peer.username;
        auto* name = CCLabelBMFont::create(label.c_str(), "bigFont.fnt");
        name->setScale(0.44f);
        name->setAnchorPoint({0.f, 0.5f});
        name->setColor({245, 245, 250});
        name->setPosition({46.f, kRowH / 2.f + 8.f});
        float nameMaxW = std::max(54.f, identityW - 56.f - (peer.isHost ? 42.f : 0.f));
        name->limitLabelWidth(nameMaxW, 0.44f, 0.2f);
        identity->addChild(name);

        if (peer.isHost) {
            auto* badge = CCLabelBMFont::create("HOST", "goldFont.fnt");
            badge->setScale(0.38f);
            badge->setAnchorPoint({0.f, 0.5f});
            badge->setPosition({
                46.f + name->getScaledContentSize().width + 6.f,
                kRowH / 2.f + 8.f
            });
            identity->addChild(badge);
        }

        std::string role;
        if (isSelf) {
            int l = mgr.currentLayer();
            role = l >= 0
                ? fmt::format(fmt::runtime(tx("Tu cuenta  |  Layer {}", "Your account  |  Layer {}")), l)
                : std::string(tx("Tu cuenta", "Your account"));
        } else {
            std::string layerTxt = (camIt != cams.end() && camIt->second.layer >= 0)
                ? fmt::format("L{}", camIt->second.layer)
                : "";
            std::string ptTxt = (camIt != cams.end() && camIt->second.playtesting) ? "Playtest" : "";
            if (!layerTxt.empty() && !ptTxt.empty()) role = layerTxt + " | " + ptTxt;
            else if (!layerTxt.empty()) role = layerTxt + (peer.appearance.accountID > 0 ? tx(" | Perfil", " | Profile") : "");
            else if (!ptTxt.empty()) role = ptTxt;
            else role = peer.appearance.accountID > 0
                ? tx("Toca para ver perfil", "Tap to view profile")
                : tx("Sin cuenta GD", "No GD account");
        }
        auto* roleLabel = CCLabelBMFont::create(role.c_str(), "chatFont.fnt");
        roleLabel->setScale(0.4f);
        roleLabel->setAnchorPoint({0.f, 0.5f});
        roleLabel->setColor({165, 170, 185});
        roleLabel->setPosition({46.f, kRowH / 2.f - 9.f});
        roleLabel->limitLabelWidth(std::max(60.f, identityW - 54.f), 0.4f, 0.2f);
        identity->addChild(roleLabel);

        row->addChild(identity, 2);

        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setContentSize(row->getContentSize());

        auto* hitZone = CCNode::create();
        hitZone->setContentSize({identityW, kRowH});
        auto* profile = CCMenuItemSpriteExtra::create(hitZone, this,
            menu_selector(CollabPeersPopup::onProfile));
        profile->m_animationEnabled = false;
        profile->setTag(peer.clientId);
        profile->setPosition({4.f + identityW / 2.f, kRowH / 2.f});
        menu->addChild(profile);

        if (!isSelf) {
            auto* actions = CCMenu::create();
            if (hasLoc) {
                auto* jumpBtn = makeButton(this, menu_selector(CollabPeersPopup::onJump), tx("Ir", "Go"), "GJ_button_02.png", 0.36f);
                jumpBtn->setTag(peer.clientId);
                actions->addChild(jumpBtn);
            }
            auto* folBtn = makeButton(
                this, menu_selector(CollabPeersPopup::onFollow),
                isFollowing ? tx("Sig.", "Fol.") : tx("Seguir", "Follow"),
                isFollowing ? "GJ_button_01.png" : "GJ_button_04.png",
                0.35f
            );
            folBtn->setTag(peer.clientId);
            actions->addChild(folBtn);

            if (canKick) {
                auto* kickBtn = makeButton(this, menu_selector(CollabPeersPopup::onKick), "X", "GJ_button_06.png", 0.38f);
                kickBtn->setTag(peer.clientId);
                actions->addChild(kickBtn);
            }
            actions->setLayout(RowLayout::create()->setGap(4.f)->setAxisAlignment(AxisAlignment::End));
            actions->setContentSize({rightControlsW - 8.f, kRowH});
            actions->updateLayout();
            actions->setPosition({kWidth - rightControlsW / 2.f - 4.f, kRowH / 2.f});
            row->addChild(actions, 3);
        }
        row->addChild(menu, 3);

        m_scroll->m_contentLayer->addChild(row);
        y -= kRowH + kPad;
    }
    m_scroll->moveToTop();
}

void CollabPeersPopup::onProfile(CCObject* sender) {
    int clientId = sender ? sender->getTag() : 0;
    if (clientId <= 0) return;

    auto peers = CollabManager::get().peers();
    auto it = std::find_if(peers.begin(), peers.end(), [clientId](PeerInfo const& peer) {
        return peer.clientId == clientId;
    });
    if (it == peers.end()) return;

    int accountID = it->appearance.accountID;
    if (accountID <= 0 && clientId == CollabManager::get().clientId()) {
        accountID = AccountVerifier::get().getAccountID();
    }
    if (accountID <= 0) {
        Notification::create(tx("Este editor no compartio una cuenta de GD", "This editor did not share a GD account"), NotificationIcon::Warning)->show();
        return;
    }

    bool ownProfile = accountID == AccountVerifier::get().getAccountID();
    if (auto* page = ProfilePage::create(accountID, ownProfile)) {
        page->show();
    }
}

void CollabPeersPopup::onJump(CCObject* sender) {
    int id = sender ? sender->getTag() : 0;
    if (id <= 0) return;
    CollabManager::get().jumpToPeer(id);
    onClose(nullptr);
}

void CollabPeersPopup::onFollow(CCObject* sender) {
    int id = sender ? sender->getTag() : 0;
    if (id <= 0) return;
    auto& mgr = CollabManager::get();
    if (mgr.followClientId() == id) mgr.clearFollow();
    else mgr.followPeer(id);
    rebuildList();
}

void CollabPeersPopup::onKick(CCObject* sender) {
    int id = sender ? sender->getTag() : 0;
    if (id <= 0) return;
    auto& mgr = CollabManager::get();
    if (!mgr.isHost()) return;
    std::string name = mgr.peerName(id);
    mgr.kickPeer(id);
    Notification::create(
        fmt::format(fmt::runtime(tx("Expulsando a {}", "Kicking {}")),
                    name.empty() ? fmt::format("#{}", id) : name),
        NotificationIcon::Info
    )->show();
    rebuildList();
}


CollabInvitePopup* CollabInvitePopup::create() {
    auto* ret = new CollabInvitePopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

CollabInvitePopup::~CollabInvitePopup() {
    if (auto* glm = GameLevelManager::get()) {
        if (glm->m_userListDelegate == this) glm->m_userListDelegate = nullptr;
    }
}

bool CollabInvitePopup::init() {
    constexpr float kPopupW = 386.f, kPopupH = 286.f;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    setTitle(tx("Invitar Amigos", "Invite Friends"));
    addInfoButton(tx("Invitar Amigos", "Invite Friends"),
        tx("Invita a tus amigos de GD a la sala. Usa el buscador para filtrar por nombre.\n"
           "<cg>Invitar</c> envia la invitacion; el amigo debe estar en linea para recibirla.",
           "Invite your GD friends to the room. Use search to filter by name.\n"
           "<cg>Invite</c> sends the invite; your friend must be online to receive it."));

    constexpr float kScrollW = 338.f, kScrollH = 156.f;
    constexpr float kScrollX = (kPopupW - kScrollW) / 2.f;
    constexpr float kScrollY = 38.f;

    const float searchY = kPopupH - 52.f;

    auto* searchMenu = CCMenu::create();
    searchMenu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(searchMenu, 5);

    auto* lupa = CCSprite::createWithSpriteFrameName("gj_findBtn_001.png");
    auto* lupaBtn = CCMenuItemSpriteExtra::create(lupa, this, menu_selector(CollabInvitePopup::onFocusSearch));
    lupaBtn->m_baseScale = 0.62f;
    lupaBtn->setScale(0.62f);
    lupaBtn->setPosition({kScrollX + 14.f, searchY});
    searchMenu->addChild(lupaBtn);

    m_search = TextInput::create(kScrollW - 96.f, tx("Buscar amigo...", "Search friend..."), "chatFont.fnt");
    m_search->setMaxCharCount(20);
    m_search->setAlignment(Label::Alignment::Left);
    m_search->setPosition({kScrollX + 32.f + (kScrollW - 96.f) / 2.f, searchY});
    m_search->setCallback([this](std::string const&) { rebuildRows(); });
    m_mainLayer->addChild(m_search, 5);

    auto* refBtn = makeButton(this, menu_selector(CollabInvitePopup::onRefresh), tx("Refrescar", "Refresh"), "GJ_button_05.png", 0.36f);
    refBtn->setPosition({kScrollX + kScrollW - 28.f, searchY});
    searchMenu->addChild(refBtn);

    auto* bg = CCScale9Sprite::create("square02b_001.png");
    bg->setContentSize({kScrollW + 10.f, kScrollH + 10.f});
    bg->setColor({0, 0, 0});
    bg->setOpacity(105);
    bg->setPosition({kScrollX + kScrollW / 2.f, kScrollY + kScrollH / 2.f});
    m_mainLayer->addChild(bg);

    m_scroll = ScrollLayer::create({kScrollW, kScrollH});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({kScrollX, kScrollY});
    m_mainLayer->addChild(m_scroll);

    m_info = CCLabelBMFont::create("", "chatFont.fnt");
    m_info->setScale(0.6f);
    m_info->setPosition({kScrollX + kScrollW / 2.f, kScrollY + kScrollH / 2.f});
    m_mainLayer->addChild(m_info, 10);

    m_count = CCLabelBMFont::create("", "goldFont.fnt");
    m_count->setScale(0.42f);
    m_count->setPosition({kPopupW / 2.f, 20.f});
    m_mainLayer->addChild(m_count, 10);

    loadFriends();
    return true;
}

void CollabInvitePopup::onFocusSearch(CCObject*) {
    if (m_search) m_search->focus();
}

void CollabInvitePopup::onRefresh(CCObject*) {
    loadFriends();
}

void CollabInvitePopup::setInfo(std::string const& text) {
    if (!m_info) return;
    m_info->setString(text.c_str());
    m_info->setVisible(!text.empty());
}

void CollabInvitePopup::loadFriends() {
    auto* glm = GameLevelManager::get();
    if (!glm) {
        setInfo(tx("No disponible", "Unavailable"));
        return;
    }
    setInfo(tx("Cargando amigos...", "Loading friends..."));
    glm->m_userListDelegate = this;
    glm->getUserList(UserListType::Friends);
}

void CollabInvitePopup::getUserListFinished(CCArray* scores, UserListType) {
    buildList(scores);
}

void CollabInvitePopup::getUserListFailed(UserListType, GJErrorCode) {
    setInfo(tx("No se pudieron cargar tus amigos.", "Could not load your friends."));
}

void CollabInvitePopup::buildList(CCArray* scores) {
    m_names.clear();
    m_friends.clear();

    if (scores) {
        for (auto* s : CCArrayExt<GJUserScore*>(scores)) {
            if (!s || s->m_accountID <= 0) continue;

            FriendEntry e;
            e.accountID = s->m_accountID;
            e.name = s->m_userName;
            e.nameLower = e.name;
            std::transform(e.nameLower.begin(), e.nameLower.end(), e.nameLower.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            e.iconType = static_cast<int>(s->m_iconType);
            switch (s->m_iconType) {
                case IconType::Ship: e.iconID = s->m_playerShip; break;
                case IconType::Ball: e.iconID = s->m_playerBall; break;
                case IconType::Ufo: e.iconID = s->m_playerUfo; break;
                case IconType::Wave: e.iconID = s->m_playerWave; break;
                case IconType::Robot: e.iconID = s->m_playerRobot; break;
                case IconType::Spider: e.iconID = s->m_playerSpider; break;
                case IconType::Swing: e.iconID = s->m_playerSwing; break;
                case IconType::Jetpack: e.iconID = s->m_playerJetpack; break;
                default: e.iconID = s->m_playerCube; break;
            }
            if (e.iconID <= 0) e.iconID = 1;
            e.color1 = s->m_color1;
            e.color2 = s->m_color2;
            e.color3 = s->m_color3;
            e.glow = s->m_glowEnabled;

            m_names[e.accountID] = e.name;
            m_friends.push_back(std::move(e));
        }
    }

    std::sort(m_friends.begin(), m_friends.end(),
        [](FriendEntry const& a, FriendEntry const& b) { return a.nameLower < b.nameLower; });

    rebuildRows();

    if (!m_friends.empty()) {
        std::vector<int> ids;
        ids.reserve(m_friends.size());
        for (auto const& f : m_friends) ids.push_back(f.accountID);

        WeakRef<CollabInvitePopup> selfRef = this;
        for (size_t offset = 0; offset < ids.size(); offset += 100) {
            size_t count = std::min<size_t>(100, ids.size() - offset);
            std::vector<int> chunk(ids.begin() + static_cast<ptrdiff_t>(offset),
                                   ids.begin() + static_cast<ptrdiff_t>(offset + count));
            paimon::status::UserStatusService::get().getBatchStatuses(
                chunk,
                [selfRef](bool ok,
                          std::unordered_map<int, paimon::status::UserStatusInfo> const& statuses,
                          paimon::status::ServerStatusSummary const&) {
                    auto self = selfRef.lock();
                    if (!self || !self->getParent() || !ok) return;

                    bool const es = paimon::loc::isSpanish();
                    for (auto& f : self->m_friends) {
                        auto it = statuses.find(f.accountID);
                        if (it == statuses.end()) continue;
                        auto const& st = it->second;
                        f.statusState = st.state;
                        f.acceptsInvites = st.acceptsInvites;
                        if (st.online) {
                            if (auto act = st.activity.formatLine(es); !act.empty()) {
                                f.statusSubtitle = act;
                            } else if (!st.customText.empty()) {
                                f.statusSubtitle = st.customText;
                            } else {
                                f.statusSubtitle = paimon::status::stateLabel(st.state, es);
                            }
                        } else if (st.lastSeen > 0) {
                            f.statusSubtitle = paimon::status::formatRelativeTime(st.lastSeen, es);
                        } else {
                            f.statusSubtitle.clear();
                        }
                    }

                    auto rankOf = [](paimon::status::PresenceState st) {
                        switch (st) {
                            case paimon::status::PresenceState::Online: return 0;
                            case paimon::status::PresenceState::Away: return 1;
                            case paimon::status::PresenceState::Dnd: return 2;
                            default: return 3;
                        }
                    };
                    std::sort(self->m_friends.begin(), self->m_friends.end(),
                        [&](FriendEntry const& a, FriendEntry const& b) {
                            int ra = rankOf(a.statusState);
                            int rb = rankOf(b.statusState);
                            if (ra != rb) return ra < rb;
                            return a.nameLower < b.nameLower;
                        });
                    self->rebuildRows();
                });
        }
    }
}

void CollabInvitePopup::rebuildRows() {
    if (!m_scroll) return;
    m_scroll->m_contentLayer->removeAllChildren();

    constexpr float kRowH = 36.f;
    constexpr float kWidth = 338.f;
    constexpr float kScrollH = 156.f;

    std::string filter = m_search ? m_search->getString() : "";
    std::transform(filter.begin(), filter.end(), filter.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::vector<FriendEntry const*> shown;
    shown.reserve(m_friends.size());
    int onlineCount = 0;
    for (auto const& e : m_friends) {
        if (e.statusState != paimon::status::PresenceState::Offline &&
            e.statusState != paimon::status::PresenceState::Invisible) {
            ++onlineCount;
        }
        if (filter.empty() || e.nameLower.find(filter) != std::string::npos) {
            shown.push_back(&e);
        }
    }

    if (m_count) {
        if (m_friends.empty()) m_count->setString("");
        else if (filter.empty()) {
            if (onlineCount > 0) {
                m_count->setString(fmt::format(
                    fmt::runtime(tx("{} amigos ({} en linea)", "{} friends ({} online)")),
                    m_friends.size(), onlineCount).c_str());
            } else {
                m_count->setString(fmt::format(
                    fmt::runtime(tx("{} amigos", "{} friends")),
                    m_friends.size()).c_str());
            }
        } else {
            m_count->setString(fmt::format(
                fmt::runtime(tx("{} de {} amigos", "{} of {} friends")),
                shown.size(), m_friends.size()).c_str());
        }
    }

    if (shown.empty()) {
        setInfo(m_friends.empty()
            ? tx("No tienes amigos en tu lista de GD.", "You have no friends on your GD list.")
            : tx("Sin resultados para tu busqueda.", "No results for your search."));
        m_scroll->m_contentLayer->setContentSize({kWidth, kScrollH});
        m_scroll->moveToTop();
        return;
    }
    setInfo("");

    auto* gm = GameManager::get();

    float total = kRowH * shown.size();
    if (total < kScrollH) total = kScrollH;
    m_scroll->m_contentLayer->setContentSize({kWidth, total});

    int i = 0;
    for (auto const* e : shown) {
        float y = total - kRowH * (i + 1);

        auto* row = CCNode::create();
        row->setContentSize({kWidth, kRowH});
        row->setPosition({0.f, y});

        auto* stripe = CCLayerColor::create(
            {255, 255, 255, static_cast<GLubyte>(i % 2 == 0 ? 26 : 10)}, kWidth, kRowH - 2.f);
        stripe->setPositionY(1.f);
        row->addChild(stripe);

        if (auto* player = SimplePlayer::create(e->iconID)) {
            IconType type = peerIconType(e->iconType);
            if (type != IconType::Cube) player->updatePlayerFrame(e->iconID, type);
            if (gm) {
                player->setColor(gm->colorForIdx(std::clamp(e->color1, 0, 1000)));
                player->setSecondColor(gm->colorForIdx(std::clamp(e->color2, 0, 1000)));
                if (e->glow) player->setGlowOutline(gm->colorForIdx(std::clamp(e->color3, 0, 1000)));
                else player->disableGlowOutline();
            }
            float maxDim = std::max(player->getContentSize().width, player->getContentSize().height);
            if (maxDim > 0.f) player->setScale((kRowH - 12.f) / maxDim);
            player->setPosition({22.f, kRowH / 2.f});
            row->addChild(player, 1);
        }

        auto* dot = PaimonDrawNode::create();
        if (dot) {
            dot->setContentSize({9.f, 9.f});
            dot->setAnchorPoint({0.5f, 0.5f});
            dot->ignoreAnchorPointForPosition(false);
            paimon::status::paintStatusBadge(dot, e->statusState, 3.5f);
            dot->setPosition({36.f, 9.f});
            row->addChild(dot, 2);
        }

        bool hasSubtitle = !e->statusSubtitle.empty();
        auto* label = CCLabelBMFont::create(e->name.c_str(), "chatFont.fnt");
        label->setAnchorPoint({0.f, 0.5f});
        label->setScale(0.75f);
        label->limitLabelWidth(190.f, 0.75f, 0.2f);
        label->setPosition({46.f, hasSubtitle ? (kRowH * 0.64f) : (kRowH / 2.f)});
        row->addChild(label);

        if (hasSubtitle) {
            auto* sub = CCLabelBMFont::create(e->statusSubtitle.c_str(), "chatFont.fnt");
            sub->setAnchorPoint({0.f, 0.5f});
            sub->setScale(0.52f);
            sub->setColor(
                e->statusState == paimon::status::PresenceState::Offline
                    ? ccColor3B{175, 175, 185}
                    : paimon::status::stateColor3B(e->statusState)
            );
            sub->limitLabelWidth(190.f, 0.52f, 0.2f);
            sub->setPosition({46.f, kRowH * 0.28f});
            row->addChild(sub);
        }

        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        bool isDnd = e->statusState == paimon::status::PresenceState::Dnd;
        char const* btnTex = isDnd
            ? "GJ_button_06.png"
            : (e->statusState == paimon::status::PresenceState::Offline ? "GJ_button_04.png" : "GJ_button_02.png");
        auto* btn = makeButton(this, menu_selector(CollabInvitePopup::onInvite), tx("Invitar", "Invite"), btnTex, 0.4f);
        btn->setTag(e->accountID);
        btn->setPosition({kWidth - 42.f, kRowH / 2.f});
        menu->addChild(btn);
        row->addChild(menu);

        m_scroll->m_contentLayer->addChild(row);
        ++i;
    }
    m_scroll->moveToTop();
}

void CollabInvitePopup::onInvite(CCObject* sender) {
    auto* item = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    int acc = sender ? sender->getTag() : 0;
    if (acc <= 0) return;
    std::string name = m_names.count(acc) ? m_names[acc] : "";

    WeakRef<CCMenuItemSpriteExtra> weakBtn = item;
    CollabManager::get().inviteUser(acc, [name, weakBtn](bool ok, bool online, std::string const& message) {
        auto icon = (ok && online) ? NotificationIcon::Success : NotificationIcon::Warning;
        std::string text = message;
        if (ok && online) {
            text = fmt::format(
                fmt::runtime(tx("Invitacion enviada a {}", "Invite sent to {}")),
                name.empty() ? std::string(tx("el usuario", "the user")) : name);
            if (auto btn = weakBtn.lock()) {
                if (auto* spr = typeinfo_cast<ButtonSprite*>(btn->getNormalImage())) {
                    spr->setString(tx("Enviada", "Sent"));
                    spr->updateBGImage("GJ_button_01.png");
                }
            }
        } else if (ok && !online) {
            if (!message.empty()) {
                text = message;
            } else {
                text = fmt::format(
                    fmt::runtime(tx("{} no esta en linea", "{} is offline")),
                    name.empty() ? std::string(tx("El usuario", "The user")) : name);
            }
        }
        Notification::create(text, icon)->show();
    });
}


CollabChatPopup* CollabChatPopup::create() {
    auto* ret = new CollabChatPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

CollabChatPopup::~CollabChatPopup() {
    auto& mgr = CollabManager::get();
    mgr.setChatOpen(false);
    mgr.sendTyping(false);
}

bool CollabChatPopup::init() {
    constexpr float kPopupW = 418.f, kPopupH = 296.f;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    setID("collab-chat"_spr);
    setTitle(tx("Chat de sala", "Room chat"));
    addInfoButton(tx("Chat de sala", "Room chat"),
        tx("Habla con los demas editores de la sala.\n"
           "Pulsa <cg>Enter</c> para enviar rapido. Escribe <cy>@pos</c> para compartir tu posicion.\n"
           "<co>Mic</c> activa tu microfono y <cr>Voz</c> silencia el audio entrante.",
           "Talk with other editors in the room.\n"
           "Press <cg>Enter</c> for quick send. Type <cy>@pos</c> to share your position.\n"
           "<co>Mic</c> toggles your microphone and <cr>Voice</c> mutes incoming audio."));

    CollabManager::get().setChatOpen(true);

    m_statusDot = CCDrawNode::create();
    m_mainLayer->addChild(m_statusDot, 5);
    m_headerLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_headerLabel->setScale(0.45f);
    m_mainLayer->addChildAtPosition(m_headerLabel, Anchor::Top, {0.f, -38.f});

    constexpr float kChatW = 378.f, kChatH = 160.f;
    m_mainLayer->addChildAtPosition(makeCard(kChatW + 8.f, kChatH + 8.f), Anchor::Center, {0.f, 16.f});

    m_scroll = ScrollLayer::create({kChatW, kChatH});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({(kPopupW - kChatW) / 2.f, 84.f});
    m_mainLayer->addChild(m_scroll, 1);

    m_emptyLabel = makeHint(tx("Aun no hay mensajes. Saluda o comparte @pos!", "No messages yet. Say hi or share @pos!"));
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChildAtPosition(m_emptyLabel, Anchor::Center, {0.f, 16.f});
    m_emptyLabel->setZOrder(5);

    m_typingLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_typingLabel->setScale(0.38f);
    m_typingLabel->setAnchorPoint({0.f, 0.5f});
    m_typingLabel->setColor({155, 200, 255});
    m_typingLabel->setPosition({22.f, 64.f});
    m_mainLayer->addChild(m_typingLabel, 3);

    m_speakingLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_speakingLabel->setScale(0.38f);
    m_speakingLabel->setAnchorPoint({0.5f, 0.5f});
    m_speakingLabel->setColor({140, 255, 140});
    m_speakingLabel->setPosition({kPopupW / 2.f, 64.f});
    m_mainLayer->addChild(m_speakingLabel, 3);

    m_micBarTrack = CCLayerColor::create({0, 0, 0, 140}, 64.f, 4.f);
    m_micBarTrack->ignoreAnchorPointForPosition(false);
    m_micBarTrack->setAnchorPoint({1.f, 0.5f});
    m_micBarTrack->setPosition({kPopupW - 22.f, 64.f});
    m_micBarTrack->setVisible(false);
    m_mainLayer->addChild(m_micBarTrack, 1);

    m_micBarFill = CCLayerColor::create({140, 255, 140, 255}, 64.f, 4.f);
    m_micBarFill->ignoreAnchorPointForPosition(false);
    m_micBarFill->setAnchorPoint({0.f, 0.5f});
    m_micBarFill->setPosition({kPopupW - 22.f - 64.f, 64.f});
    m_micBarFill->setScaleX(0.f);
    m_micBarFill->setVisible(false);
    m_mainLayer->addChild(m_micBarFill, 2);

    m_input = TextInput::create(200.f, tx("Mensaje (@pos = coord)", "Message (@pos = coord)"), "chatFont.fnt");
    m_input->setMaxCharCount(200);
    m_input->setPosition({120.f, 34.f});
    m_input->setCallback([](std::string const& val) {
        CollabManager::get().sendTyping(!trim(val).empty());
    });
    m_input->setEnterCallback([this](std::string const&) {
        this->onSend(nullptr);
    });
    m_mainLayer->addChild(m_input, 4);

    auto* menu = CCMenu::create();
    paimon::emotes::EmoteInputContext ctx;
    geode::Ref<cocos2d::CCNode> inputRef = m_input;
    ctx.getText = [inputRef]() -> std::string {
        auto* ti = static_cast<geode::TextInput*>(inputRef.data());
        return ti ? std::string(ti->getString()) : std::string();
    };
    ctx.setText = [inputRef](std::string const& t) {
        if (auto* ti = static_cast<geode::TextInput*>(inputRef.data())) ti->setString(t);
    };
    ctx.charLimit = 200;
    if (auto* emoteBtn = paimon::emotes::EmoteButton::create(ctx)) {
        emoteBtn->setScale(0.86f);
        menu->addChild(emoteBtn);
    }

    auto* sendBtn = makeButton(this, menu_selector(CollabChatPopup::onSend), tx("Enviar", "Send"), "GJ_button_01.png", 0.44f);
    menu->addChild(sendBtn);

    m_micSprite = ButtonSprite::create("Mic", "bigFont.fnt", "GJ_button_06.png", 0.44f);
    m_micSprite->setScale(0.76f);
    menu->addChild(CCMenuItemSpriteExtra::create(m_micSprite, this, menu_selector(CollabChatPopup::onMic)));

    m_deafenSprite = ButtonSprite::create(tx("Voz", "Voice"), "bigFont.fnt", "GJ_button_02.png", 0.44f);
    m_deafenSprite->setScale(0.76f);
    menu->addChild(CCMenuItemSpriteExtra::create(m_deafenSprite, this, menu_selector(CollabChatPopup::onDeafen)));

    menu->setLayout(RowLayout::create()->setGap(5.f)->setDefaultScaleLimits(0.5f, 1.f));
    menu->updateLayout();
    menu->setPosition({312.f, 34.f});
    m_mainLayer->addChild(menu, 4);

    refresh();
    this->schedule(schedule_selector(CollabChatPopup::refresh), 0.15f);
    this->schedule(schedule_selector(CollabChatPopup::tickVoice));
    return true;
}

void CollabChatPopup::onSend(CCObject*) {
    if (!m_input) return;
    std::string text = trim(std::string(m_input->getString()));
    if (text.empty()) return;
    if (!CollabManager::get().connected()) {
        showAlert(tx("No estas conectado a ninguna sala.", "You are not connected to any room."));
        return;
    }
    CollabManager::get().sendChat(text);
    m_input->setString("");
}

void CollabChatPopup::onMic(CCObject*) {
    if (!Mod::get()->getSettingValue<bool>("collab-voice")) {
        Notification::create(
            tx("El chat de voz esta desactivado en los ajustes", "Voice chat is disabled in settings"),
            NotificationIcon::Warning)->show();
        return;
    }
    auto& voice = CollabVoice::get();
    voice.setMicEnabled(!voice.micEnabled());
}

void CollabChatPopup::onDeafen(CCObject*) {
    auto& voice = CollabVoice::get();
    voice.setDeafened(!voice.deafened());
}

void CollabChatPopup::onJumpCoord(CCObject* sender) {
    int idx = sender ? sender->getTag() : -1;
    if (idx < 0 || static_cast<size_t>(idx) >= m_jumpCoords.size()) return;
    auto [x, y] = m_jumpCoords[static_cast<size_t>(idx)];
    CollabManager::get().jumpToPosition(x, y);
    onClose(nullptr);
}

void CollabChatPopup::refresh(float) {
    auto& mgr = CollabManager::get();
    auto& voice = CollabVoice::get();
    mgr.markChatRead();

    bool connected = mgr.connected();
    int connState = connected ? 1 : 0;
    if (m_statusDot && connState != m_connShown) {
        m_connShown = connState;
        m_statusDot->clear();
        m_statusDot->drawDot({0.f, 0.f}, 4.f,
            connected ? ccColor4F{0.35f, 0.95f, 0.45f, 1.f} : ccColor4F{0.95f, 0.4f, 0.4f, 1.f});
    }
    if (m_headerLabel) {
        std::string header;
        if (connected) {
            int n = mgr.peerCount();
            header = fmt::format(
                fmt::runtime(tx("Sala {}  -  {} {}", "Room {}  -  {} {}")),
                mgr.roomCode(), n,
                n == 1 ? "editor" : tx("editores", "editors"));
        } else {
            header = tx("Sin conexion a ninguna sala", "Not connected to any room");
        }
        m_headerLabel->setString(header.c_str());
        m_headerLabel->limitLabelWidth(310.f, 0.45f, 0.2f);
        if (m_statusDot) {
            float half = m_headerLabel->getContentSize().width * m_headerLabel->getScale() / 2.f;
            auto center = m_headerLabel->getPosition();
            m_statusDot->setPosition({center.x - half - 9.f, center.y});
        }
    }

    if (m_typingLabel) {
        auto typers = mgr.typingPeers();
        if (typers.empty()) {
            m_typingLabel->setString("");
        } else {
            std::string who = typers.size() == 1
                ? fmt::format(fmt::runtime(tx("{} escribe...", "{} is typing...")), typers[0])
                : fmt::format(fmt::runtime(tx("{} escriben...", "{} typing...")), typers.size());
            m_typingLabel->setString(who.c_str());
            m_typingLabel->limitLabelWidth(130.f, 0.38f, 0.2f);
        }
    }

    if (m_speakingLabel) {
        std::string speaking;
        if (voice.transmitting()) speaking = tx("Tu", "You");
        for (auto const& s : voice.speakingNow()) {
            if (!speaking.empty()) speaking += ", ";
            speaking += s.name;
        }
        m_speakingLabel->setString(
            speaking.empty() ? ""
                             : fmt::format(fmt::runtime(tx("Hablando: {}", "Speaking: {}")), speaking).c_str());
        m_speakingLabel->limitLabelWidth(160.f, 0.38f, 0.15f);
    }

    if (m_micSprite) {
        m_micSprite->updateBGImage(voice.micEnabled() ? "GJ_button_01.png" : "GJ_button_06.png");
    }
    if (m_deafenSprite) {
        m_deafenSprite->updateBGImage(voice.deafened() ? "GJ_button_06.png" : "GJ_button_02.png");
    }

    if (mgr.chatRevision() == m_lastRevision) return;
    m_lastRevision = mgr.chatRevision();
    rebuildMessages();
}

void CollabChatPopup::rebuildMessages() {
    if (!m_scroll) return;
    auto history = CollabManager::get().recentChat(80);
    if (m_emptyLabel) m_emptyLabel->setVisible(history.empty());

    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();
    m_jumpCoords.clear();

    constexpr float kPadX = 8.f, kPadY = 6.f, kGapY = 4.f;
    float const width = m_scroll->getContentSize().width;
    float const viewH = m_scroll->getContentSize().height;

    struct Row {
        CCNode* node;
        float height;
    };
    std::vector<Row> rows;
    rows.reserve(history.size());
    float total = kPadY * 2.f;
    for (auto const& msg : history) {
        float textW = msg.hasJump ? (width - kPadX * 2.f - 34.f) : (width - kPadX * 2.f);
        auto* lineNode = buildChatLine(msg, 0.48f, textW);
        if (!lineNode) continue;

        float h = std::max(lineNode->getContentSize().height * lineNode->getScaleY(), 12.f);
        if (msg.hasJump) {
            auto* rowWrap = CCNode::create();
            rowWrap->setContentSize({width - kPadX * 2.f, std::max(h, 16.f)});
            lineNode->setPosition({0.f, (rowWrap->getContentHeight() - h) * 0.5f});
            rowWrap->addChild(lineNode);

            auto* menu = CCMenu::create();
            menu->setPosition({0.f, 0.f});
            auto* jumpBtn = makeButton(this, menu_selector(CollabChatPopup::onJumpCoord),
                                       tx("Ir", "Go"), "GJ_button_02.png", 0.3f);
            jumpBtn->setTag(static_cast<int>(m_jumpCoords.size()));
            m_jumpCoords.emplace_back(msg.jumpX, msg.jumpY);
            jumpBtn->setPosition({width - kPadX * 2.f - 14.f, rowWrap->getContentHeight() * 0.5f});
            menu->addChild(jumpBtn);
            rowWrap->addChild(menu);

            rows.push_back({rowWrap, rowWrap->getContentHeight()});
            total += rowWrap->getContentHeight() + kGapY;
        } else {
            rows.push_back({lineNode, h});
            total += h + kGapY;
        }
    }
    if (!rows.empty()) total -= kGapY;

    float contentH = std::max(total, viewH);
    content->setContentSize({width, contentH});

    float y = contentH - kPadY;
    for (auto const& row : rows) {
        y -= row.height;
        row.node->setPosition({kPadX, y});
        content->addChild(row.node);
        y -= kGapY;
    }

    content->setPosition({0.f, 0.f});
}

void CollabChatPopup::tickVoice(float dt) {
    auto& voice = CollabVoice::get();
    bool micOn = voice.micEnabled();
    if (m_micBarTrack) m_micBarTrack->setVisible(micOn);
    if (m_micBarFill) m_micBarFill->setVisible(micOn);
    if (!micOn) {
        m_micShown = 0.f;
        return;
    }
    float target = voice.localLevel();
    float k = target > m_micShown ? 16.f : 6.f;
    m_micShown += (target - m_micShown) * std::min(1.f, k * dt);
    if (m_micBarFill) m_micBarFill->setScaleX(std::clamp(m_micShown, 0.f, 1.f));
}

} // namespace paimon::collab
