#include "../../utils/Base64.hpp"
#include "CollabOverlay.hpp"

#include "CollabEmotes.hpp"
#include "CollabManager.hpp"
#include "CollabPopups.hpp"
#include "CollabSmoothing.hpp"
#include "CollabVoice.hpp"
#include "../editor-suite/EditorModule.hpp"
#include "../editor-suite/EditorEvents.hpp"
#include "../../utils/ImageLoadHelper.hpp"
#include "../../utils/Localization.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/ui/Notification.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>

using namespace geode::prelude;

namespace paimon::collab {

namespace {

using paimon::loc::tx;

constexpr float kTagBaseScale = 0.45f;
constexpr size_t kMaxConcurrentFlashes = 48;
constexpr float kFlashLife = 0.45f;

constexpr int   kMaxToasts        = 3;
constexpr float kToastHold        = 4.0f;
constexpr float kToastEnter       = 0.35f;
constexpr float kToastExit        = 0.28f;
constexpr float kToastGap         = 5.f;
constexpr float kToastTopMargin   = 44.f;
constexpr float kToastRightMargin = 54.f;
constexpr int   kToastMoveTag     = 71;

constexpr float kChipHeight  = 24.f;
constexpr float kChipGap     = 6.f;
constexpr int   kChipMoveTag = 72;

constexpr float kDockTopMargin = 14.f;
constexpr float kDockHeight    = 24.f;
constexpr float kStatusPillH   = 18.f;

constexpr size_t kTrailMaxPts = 14;
constexpr float kTrailMinDist = 18.f;
constexpr float kTrailDrainEvery = 0.2f;
constexpr float kCursorSmoothingHalfLife = 0.042f;
constexpr float kCursorSettleDistancePx = 0.1f;
constexpr float kCursorTeleportViewports = 2.5f;
constexpr float kHeatRedrawEvery = 0.35f;
constexpr int kMaxRemoteCursorDimension = 512;

ccColor4F drawColor(ccColor3B c, float alpha) {
    float a = std::clamp(alpha, 0.f, 1.f);
    return {c.r / 255.f * a, c.g / 255.f * a, c.b / 255.f * a, a};
}

float outlineWidth(float zoom, float px) {
    return std::clamp(px / (zoom > 0.f ? zoom : 1.f), 0.3f, 14.f);
}

bool customCursorsEnabled() {
    return paimon::editor::featureEnabled("collab-custom-cursors");
}

std::vector<uint8_t> decodeBase64(std::string const& input) {
    std::vector<uint8_t> out;
    if (input.empty() || input.size() > kMaxCursorDataLength) return out;
    if (!paimon::base64Decode(input, out) || out.size() > kMaxCursorAssetBytes) return {};
    return out;
}

CCSprite* createRemoteCursor(PeerAppearance const& appearance) {
    auto data = decodeBase64(appearance.cursorData);
    if (data.empty()) return nullptr;
    if (!ImageLoadHelper::isSafeStbMagic(data.data(), data.size())) return nullptr;

    int width = 0;
    int height = 0;
    int channels = 0;
    if (!stbi_info_from_memory(data.data(), static_cast<int>(data.size()),
                               &width, &height, &channels) ||
        width <= 0 || height <= 0 || width > kMaxRemoteCursorDimension ||
        height > kMaxRemoteCursorDimension) return nullptr;

    auto loaded = ImageLoadHelper::loadWithSTBFromMemory(data.data(), data.size(), false);
    if (!loaded.success || !loaded.texture) return nullptr;
    auto* sprite = CCSprite::createWithTexture(loaded.texture);
    loaded.texture->release();
    if (!sprite) return nullptr;
    float targetSize = std::max(4.f, 100.f * appearance.cursorScale);
    geode::cocos::limitNodeSize(sprite, {targetSize, targetSize}, 999.f, 0.0001f);
    sprite->setAnchorPoint({0.f, 1.f});
    sprite->setOpacity(static_cast<GLubyte>(appearance.cursorOpacity));
    return sprite;
}

IconType peerIconTypeLocal(int raw) {
    switch (raw) {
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

void fadeOutTree(CCNode* node, float duration) {
    if (!node) return;
    if (typeinfo_cast<CCRGBAProtocol*>(node)) {
        node->stopAllActions();
        node->runAction(CCFadeOut::create(duration));
    }
    if (auto* kids = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(kids)) fadeOutTree(child, duration);
    }
}

void fadeInTree(CCNode* node, float duration) {
    if (!node) return;
    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
        GLubyte target = rgba->getOpacity();
        rgba->setOpacity(0);
        node->runAction(CCFadeTo::create(duration, target));
    }
    if (auto* kids = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(kids)) fadeInTree(child, duration);
    }
}

ButtonSprite* makeDockBtnSprite(char const* text, char const* bg, float textScale = 0.36f) {
    auto* spr = ButtonSprite::create(text, 0, false, "goldFont.fnt", bg, 17.f, textScale);
    return spr;
}

int rttBucket(int rttMs, bool recovering, ConnState st) {
    if (recovering || st == ConnState::Connecting) return 3; // pulsing/syncing
    if (rttMs < 0) return -1;
    if (rttMs < 120) return 0; // green
    if (rttMs < 280) return 1; // yellow
    return 2;                  // red
}

ccColor4F rttDotColor(int bucket) {
    switch (bucket) {
        case 0:  return {0.30f, 0.92f, 0.45f, 1.f};
        case 1:  return {0.98f, 0.80f, 0.25f, 1.f};
        case 2:  return {0.95f, 0.34f, 0.34f, 1.f};
        case 3:  return {0.38f, 0.78f, 1.00f, 1.f};
        default: return {0.65f, 0.68f, 0.76f, 1.f};
    }
}

} // namespace

CollabEditorOverlay* CollabEditorOverlay::create(LevelEditorLayer* editor) {
    auto* ret = new CollabEditorOverlay();
    if (ret && ret->init(editor)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CollabEditorOverlay::init(LevelEditorLayer* editor) {
    if (!CCNode::init()) return false;
    m_editor = editor;
    setID("collab-overlay"_spr);

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    setContentSize(winSize);

    m_toastLayer = CCNode::create();
    m_toastLayer->setPosition({0.f, 0.f});
    m_toastLayer->setContentSize(winSize);
    m_toastLayer->setZOrder(500);
    addChild(m_toastLayer);

    m_voiceLayer = CCNode::create();
    m_voiceLayer->setPosition({0.f, 0.f});
    m_voiceLayer->setContentSize(winSize);
    m_voiceLayer->setZOrder(510);
    addChild(m_voiceLayer);

    m_edgeMenu = CCMenu::create();
    m_edgeMenu->setPosition({0.f, 0.f});
    m_edgeMenu->setContentSize(winSize);
    m_edgeMenu->setZOrder(515);
    addChild(m_edgeMenu);

    m_statusBg = CCScale9Sprite::create("square02b_001.png");
    m_statusBg->setColor({14, 18, 28});
    m_statusBg->setOpacity(205);
    m_statusBg->setAnchorPoint({0.5f, 0.5f});
    m_statusBg->setZOrder(520);
    m_statusBg->setVisible(false);
    addChild(m_statusBg);

    m_statusBanner = CCLabelBMFont::create("", "chatFont.fnt");
    m_statusBanner->setScale(0.42f);
    m_statusBg->addChild(m_statusBanner);

    m_dockRoot = CCNode::create();
    m_dockRoot->setAnchorPoint({0.5f, 0.5f});
    m_dockRoot->setZOrder(530);
    addChild(m_dockRoot);

    m_dockBg = CCScale9Sprite::create("square02b_001.png");
    m_dockBg->setColor({12, 15, 24});
    m_dockBg->setOpacity(210);
    m_dockBg->setAnchorPoint({0.5f, 0.5f});
    m_dockRoot->addChild(m_dockBg, 0);

    m_controls = CCMenu::create();
    m_controls->ignoreAnchorPointForPosition(false);
    m_controls->setAnchorPoint({0.5f, 0.5f});
    m_dockRoot->addChild(m_controls, 2);

    m_showDock = Mod::get()->getSettingValue<bool>("collab-show-dock");
    rebuildDock();
    layoutHudBar();
    applyVisibility();

    m_uiShowListener = paimon::editor::EditorUIShowEvent().listen(
        [this](EditorUI* ui, bool shown) {
            if (!ui || ui->m_editorLayer != m_editor) return false;
            m_editorUiHidden = !shown;
            applyVisibility();
            return false;
        }
    );

    CollabManager::get().setOverlay(this);
    schedule(schedule_selector(CollabEditorOverlay::refresh), 0.1f);
    schedule(schedule_selector(CollabEditorOverlay::updatePresence));
    schedule(schedule_selector(CollabEditorOverlay::updateVoice));
    return true;
}

CollabEditorOverlay::~CollabEditorOverlay() {
    unscheduleAllSelectors();
    stopAllActions();
    m_uiShowListener.destroy();
    CollabManager::get().clearOverlay(this);

    for (auto& [id, tag] : m_tags) {
        if (tag && tag->getParent()) tag->removeFromParent();
    }
    m_tags.clear();
    for (auto& [id, sel] : m_selections) {
        if (sel.draw && sel.draw->getParent()) sel.draw->removeFromParent();
        if (sel.label && sel.label->getParent()) sel.label->removeFromParent();
    }
    m_selections.clear();
    for (auto& [id, cam] : m_cameras) {
        if (cam.ghostRoot && cam.ghostRoot->getParent()) cam.ghostRoot->removeFromParent();
        if (cam.trail && cam.trail->getParent()) cam.trail->removeFromParent();
        if (cam.label && cam.label->getParent()) cam.label->removeFromParent();
        if (cam.playBadge && cam.playBadge->getParent()) cam.playBadge->removeFromParent();
    }
    m_cameras.clear();
    for (auto& [id, z] : m_workZones) {
        if (z.draw && z.draw->getParent()) z.draw->removeFromParent();
        if (z.label && z.label->getParent()) z.label->removeFromParent();
    }
    m_workZones.clear();
    for (auto& flash : m_flashes) {
        if (flash.node && flash.node->getParent()) flash.node->removeFromParent();
    }
    m_flashes.clear();
    if (m_heatDraw && m_heatDraw->getParent()) m_heatDraw->removeFromParent();
    m_heatDraw = nullptr;
    clearEdgeIndicators();
}

void CollabEditorOverlay::rebuildDock() {
    if (!m_controls || !m_dockRoot || !m_dockBg) return;

    m_controls->removeAllChildrenWithCleanup(true);
    m_rttDot = nullptr;
    m_roomPillLabel = nullptr;
    m_roomSpr = nullptr;
    m_chatSpr = nullptr;
    m_unreadBadge = nullptr;
    m_unreadLabel = nullptr;
    m_micSpr = nullptr;
    m_deafenSpr = nullptr;
    m_followSpr = nullptr;
    m_eyeSpr = nullptr;

    auto& mgr = CollabManager::get();
    bool conn = mgr.connected() || mgr.state() == ConnState::Connecting;
    m_builtConnected = conn;
    m_builtCollapsed = m_collapsed;

    if (!conn) {
        m_dockRoot->setContentSize({0.f, 0.f});
        m_dockRoot->setVisible(false);
        return;
    }

    // Connected: Room/Peers pill
    m_roomSpr = makeDockBtnSprite("  0", "GJ_button_01.png", 0.36f);
    if (m_roomSpr) {
        m_rttDot = CCDrawNode::create();
        m_rttDot->setPosition({10.f, m_roomSpr->getContentHeight() / 2.f});
        m_roomSpr->addChild(m_rttDot, 5);
    }
    auto* roomBtn = CCMenuItemSpriteExtra::create(
        m_roomSpr, this, menu_selector(CollabEditorOverlay::onRoomButton)
    );
    roomBtn->setID("collab-room-pill"_spr);
    m_controls->addChild(roomBtn);

    // Relocated Chat button + unread counter badge
    m_chatSpr = makeDockBtnSprite("Chat", "GJ_button_02.png", 0.36f);
    auto* chatBtn = CCMenuItemSpriteExtra::create(
        m_chatSpr, this, menu_selector(CollabEditorOverlay::onChatButton)
    );
    chatBtn->setID("collab-chat-button"_spr);
    if (chatBtn) {
        auto* badge = CCNode::create();
        badge->setContentSize({13.f, 13.f});
        badge->setAnchorPoint({0.5f, 0.5f});
        badge->setPosition({chatBtn->getContentWidth() - 2.f, chatBtn->getContentHeight() - 2.f});
        badge->setZOrder(10);
        badge->setVisible(false);
        auto* circle = CCDrawNode::create();
        circle->drawDot({6.5f, 6.5f}, 6.5f, {0.92f, 0.22f, 0.25f, 1.f});
        badge->addChild(circle);
        m_unreadLabel = CCLabelBMFont::create("1", "bigFont.fnt");
        m_unreadLabel->setScale(0.28f);
        m_unreadLabel->setPosition({6.5f, 7.f});
        badge->addChild(m_unreadLabel, 1);
        chatBtn->addChild(badge);
        m_unreadBadge = badge;
    }
    m_controls->addChild(chatBtn);

    if (!m_collapsed) {
        m_micSpr = makeDockBtnSprite("Mic", "GJ_button_04.png", 0.35f);
        auto* micBtn = CCMenuItemSpriteExtra::create(
            m_micSpr, this, menu_selector(CollabEditorOverlay::onMicButton)
        );
        micBtn->setID("collab-mic-button"_spr);
        m_controls->addChild(micBtn);

        m_deafenSpr = makeDockBtnSprite(tx("Voz", "Voice"), "GJ_button_02.png", 0.35f);
        auto* deafBtn = CCMenuItemSpriteExtra::create(
            m_deafenSpr, this, menu_selector(CollabEditorOverlay::onDeafenButton)
        );
        deafBtn->setID("collab-deafen-button"_spr);
        m_controls->addChild(deafBtn);

        auto* pingSpr = makeDockBtnSprite("Ping", "GJ_button_05.png", 0.35f);
        auto* pingBtn = CCMenuItemSpriteExtra::create(
            pingSpr, this, menu_selector(CollabEditorOverlay::onPingButton)
        );
        pingBtn->setID("collab-ping-button"_spr);
        m_controls->addChild(pingBtn);

        m_followSpr = makeDockBtnSprite(tx("Seguir", "Follow"), "GJ_button_04.png", 0.33f);
        auto* followBtn = CCMenuItemSpriteExtra::create(
            m_followSpr, this, menu_selector(CollabEditorOverlay::onFollowButton)
        );
        followBtn->setID("collab-follow-button"_spr);
        m_controls->addChild(followBtn);

        m_eyeSpr = makeDockBtnSprite(tx("Ver", "View"), "GJ_button_02.png", 0.35f);
        auto* eyeBtn = CCMenuItemSpriteExtra::create(
            m_eyeSpr, this, menu_selector(CollabEditorOverlay::onEyeButton)
        );
        eyeBtn->setID("collab-eye-button"_spr);
        m_controls->addChild(eyeBtn);
    }

    auto* colSpr = makeDockBtnSprite(m_collapsed ? "+" : "-", "GJ_button_04.png", 0.38f);
    auto* colBtn = CCMenuItemSpriteExtra::create(
        colSpr, this, menu_selector(CollabEditorOverlay::onCollapseButton)
    );
    colBtn->setID("collab-collapse-button"_spr);
    m_controls->addChild(colBtn);

    m_controls->setLayout(
        RowLayout::create()->setGap(3.5f)->setAutoScale(false)
    );
    m_controls->updateLayout();

    float w = std::max(96.f, m_controls->getContentSize().width + 12.f);
    m_dockRoot->setContentSize({w, kDockHeight});
    m_dockBg->setContentSize({w, kDockHeight});
    m_dockBg->setPosition({w / 2.f, kDockHeight / 2.f});
    m_controls->setPosition({w / 2.f, kDockHeight / 2.f});

    m_lastPeerCount = -1;
    m_lastRttBucket = -2;
    m_lastUnread = -1;
    m_lastMic = !CollabVoice::get().micEnabled();
    m_lastDeafen = !CollabVoice::get().deafened();
    m_lastFollow = !(mgr.followClientId() > 0);
    m_lastEye = !mgr.presenceVisible();
    updateDockState();
}

void CollabEditorOverlay::updateDockState() {
    auto& mgr = CollabManager::get();
    bool conn = mgr.connected() || mgr.state() == ConnState::Connecting;
    if (conn != m_builtConnected || m_collapsed != m_builtCollapsed) {
        rebuildDock();
        layoutHudBar();
        applyVisibility();
        return;
    }
    if (!conn) return;

    int peers = mgr.peerCount();
    if (m_roomSpr && peers != m_lastPeerCount) {
        m_lastPeerCount = peers;
        std::string txt = fmt::format("  {}{}", std::max(0, peers),
                                      mgr.permissions().locked ? "*" : "");
        m_roomSpr->setString(txt.c_str());
        if (m_rttDot) m_rttDot->setPosition({8.f, m_roomSpr->getContentHeight() / 2.f});
        m_controls->updateLayout();
        float w = std::max(96.f, m_controls->getContentSize().width + 12.f);
        m_dockRoot->setContentSize({w, kDockHeight});
        m_dockBg->setContentSize({w, kDockHeight});
        m_dockBg->setPosition({w / 2.f, kDockHeight / 2.f});
        m_controls->setPosition({w / 2.f, kDockHeight / 2.f});
    }

    int bucket = rttBucket(mgr.stats().rttMs, mgr.isRecovering(), mgr.state());
    if (m_rttDot && bucket != m_lastRttBucket) {
        m_lastRttBucket = bucket;
        m_rttDot->clear();
        m_rttDot->drawDot({0.f, 0.f}, 3.5f, rttDotColor(bucket));
    }

    int unread = mgr.unreadChatCount();
    if (m_unreadBadge && unread != m_lastUnread) {
        m_lastUnread = unread;
        m_unreadBadge->setVisible(unread > 0);
        if (unread > 0 && m_unreadLabel) {
            m_unreadLabel->setString(unread > 9 ? "9+" : std::to_string(unread).c_str());
        }
    }

    auto& voice = CollabVoice::get();
    bool mic = voice.micEnabled();
    if (m_micSpr && mic != m_lastMic) {
        m_lastMic = mic;
        m_micSpr->updateBGImage(mic ? "GJ_button_01.png" : "GJ_button_04.png");
    }
    bool deaf = voice.deafened();
    if (m_deafenSpr && deaf != m_lastDeafen) {
        m_lastDeafen = deaf;
        m_deafenSpr->updateBGImage(deaf ? "GJ_button_06.png" : "GJ_button_02.png");
    }
    bool following = mgr.followClientId() > 0;
    if (m_followSpr && following != m_lastFollow) {
        m_lastFollow = following;
        m_followSpr->updateBGImage(following ? "GJ_button_01.png" : "GJ_button_04.png");
    }
    bool eye = mgr.presenceVisible();
    if (m_eyeSpr && eye != m_lastEye) {
        m_lastEye = eye;
        m_eyeSpr->updateBGImage(eye ? "GJ_button_02.png" : "GJ_button_04.png");
        m_eyeSpr->setOpacity(eye ? 255 : 140);
    }
}

void CollabEditorOverlay::toggleDock() {
    m_showDock = !m_showDock;
    Mod::get()->setSettingValue("collab-show-dock", m_showDock);
    rebuildDock();
    layoutHudBar();
    applyVisibility();
    Notification::create(
        m_showDock ? tx("Barra Collab visible", "Collab bar visible")
                   : tx("Barra Collab oculta", "Collab bar hidden"),
        NotificationIcon::Info
    )->show();
}

void CollabEditorOverlay::triggerRoom() { onRoomButton(nullptr); }
void CollabEditorOverlay::triggerChat() { onChatButton(nullptr); }
void CollabEditorOverlay::triggerMic() { onMicButton(nullptr); }
void CollabEditorOverlay::triggerDeafen() { onDeafenButton(nullptr); }
void CollabEditorOverlay::triggerFollow() { onFollowButton(nullptr); }
void CollabEditorOverlay::triggerPresence() { onEyeButton(nullptr); }

void CollabEditorOverlay::triggerPing(bool atCursor) {
    auto& mgr = CollabManager::get();
    if (!mgr.connected() || mgr.isApplyingRemote()) return;
    auto* layer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!layer) return;
#if defined(GEODE_IS_DESKTOP)
    if (atCursor) {
        auto world = layer->convertToNodeSpace(geode::cocos::getMousePos());
        mgr.sendPing(world.x, world.y);
        return;
    }
#else
    (void)atCursor;
#endif
    auto win = CCDirector::sharedDirector()->getWinSize();
    CCPoint world = layer->convertToNodeSpace(ccp(win.width / 2.f, win.height / 2.f));
    mgr.sendPing(world.x, world.y);
}

void CollabEditorOverlay::onRoomButton(CCObject*) {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (auto* existing = scene ? scene->getChildByIDRecursive("collab-room"_spr) : nullptr) {
        if (auto* popup = typeinfo_cast<CollabRoomPopup*>(existing)) popup->onClose(nullptr);
        return;
    }
    if (auto* popup = CollabRoomPopup::create(m_editor ? m_editor->m_level : nullptr)) {
        popup->show();
    }
}

void CollabEditorOverlay::onChatButton(CCObject*) {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (auto* existing = scene ? scene->getChildByID("collab-chat"_spr) : nullptr) {
        if (auto* popup = typeinfo_cast<CollabChatPopup*>(existing)) popup->onClose(nullptr);
        return;
    }
    if (auto* popup = CollabChatPopup::create()) popup->show();
}

void CollabEditorOverlay::onMicButton(CCObject*) {
    if (!Mod::get()->getSettingValue<bool>("collab-voice")) {
        Notification::create(
            tx("El chat de voz esta desactivado en los ajustes", "Voice chat is disabled in settings"),
            NotificationIcon::Warning)->show();
        return;
    }
    auto& voice = CollabVoice::get();
    voice.setMicEnabled(!voice.micEnabled());
    Notification::create(
        voice.micEnabled() ? tx("Microfono activado", "Microphone enabled")
                           : tx("Microfono silenciado", "Microphone muted"),
        NotificationIcon::Info
    )->show();
    updateDockState();
}

void CollabEditorOverlay::onDeafenButton(CCObject*) {
    auto& voice = CollabVoice::get();
    voice.setDeafened(!voice.deafened());
    Notification::create(
        voice.deafened() ? tx("Audio de sala silenciado", "Room audio muted")
                         : tx("Audio de sala activado", "Room audio enabled"),
        NotificationIcon::Info
    )->show();
    updateDockState();
}

void CollabEditorOverlay::onPingButton(CCObject*) {
    triggerPing(false);
}

void CollabEditorOverlay::onFollowButton(CCObject*) {
    auto& mgr = CollabManager::get();
    if (!mgr.connected()) return;
    auto name = mgr.cycleFollowPeer();
    if (name.empty()) {
        Notification::create("Follow off", NotificationIcon::Info)->show();
    } else {
        Notification::create(
            fmt::format(fmt::runtime(tx("Siguiendo a {}", "Following {}")), name),
            NotificationIcon::Info)->show();
    }
    updateDockState();
}

void CollabEditorOverlay::onEyeButton(CCObject*) {
    auto& mgr = CollabManager::get();
    mgr.setPresenceVisible(!mgr.presenceVisible());
    Notification::create(
        mgr.presenceVisible() ? tx("Presencia visible", "Presence visible")
                              : tx("Presencia oculta", "Presence hidden"),
        NotificationIcon::Info
    )->show();
    applyVisibility();
    updateDockState();
}

void CollabEditorOverlay::onCollapseButton(CCObject*) {
    m_collapsed = !m_collapsed;
    rebuildDock();
    layoutHudBar();
    applyVisibility();
}

void CollabEditorOverlay::onEdgeJump(CCObject* sender) {
    int id = sender ? sender->getTag() : 0;
    if (id > 0) CollabManager::get().jumpToPeer(id);
}

void CollabEditorOverlay::clearSelectionNode(int clientId) {
    auto it = m_selections.find(clientId);
    if (it == m_selections.end()) return;
    if (it->second.draw && it->second.draw->getParent()) it->second.draw->removeFromParent();
    if (it->second.label && it->second.label->getParent()) it->second.label->removeFromParent();
    m_selections.erase(it);
}

void CollabEditorOverlay::onPeerSelectionCleared(int clientId) {
    clearSelectionNode(clientId);
}

void CollabEditorOverlay::onPeerSelection(int clientId, std::string const& name,
                                          std::vector<CCRect> const& rects) {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer) return;
    if (rects.empty()) {
        clearSelectionNode(clientId);
        return;
    }

    auto color = peerColor(clientId);
    float zoom = overlayZoom();
    auto border = drawColor(color, 0.9f);
    auto fill = drawColor(color, 0.07f);
    float lineWidth = outlineWidth(zoom, 1.6f);

    SelectionOverlay* slot = nullptr;
    auto it = m_selections.find(clientId);
    if (it != m_selections.end() && it->second.draw && it->second.draw->getParent()) {
        slot = &it->second;
        slot->draw->clear();
    } else {
        clearSelectionNode(clientId);
        SelectionOverlay overlay;
        overlay.draw = CCDrawNode::create();
        if (!overlay.draw) return;
        overlay.draw->setZOrder(8900);
        overlay.draw->setVisible(m_presenceVisible);
        objectLayer->addChild(overlay.draw);
        m_selections[clientId] = std::move(overlay);
        slot = &m_selections[clientId];
    }

    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (auto const& r : rects) {
        minX = std::min(minX, r.origin.x);
        minY = std::min(minY, r.origin.y);
        maxX = std::max(maxX, r.origin.x + r.size.width);
        maxY = std::max(maxY, r.origin.y + r.size.height);
        slot->draw->drawRect(r, fill, lineWidth, border, BorderAlignment::Inside);
    }

    CCLabelBMFont* label = (slot->label && slot->label->getParent()) ? slot->label.data() : nullptr;
    if (!label) {
        label = CCLabelBMFont::create(name.c_str(), "chatFont.fnt");
        if (label) {
            label->setZOrder(8901);
            objectLayer->addChild(label);
            slot->label = label;
        }
    }
    if (label) {
        if (slot->lastText != name) {
            slot->lastText = name;
            label->setString(name.c_str());
        }
        label->setColor(color);
        label->setOpacity(220);
        label->setScale(zoom > 0.f ? std::clamp(0.4f / zoom, 0.08f, 5.f) : 0.4f);
        label->setPosition({(minX + maxX) * 0.5f, maxY + 10.f});
        label->setVisible(m_presenceVisible);
        label->stopAllActions();
        label->runAction(CCSequence::create(
            CCDelayTime::create(6.f),
            CCFadeOut::create(1.5f),
            nullptr
        ));
    }
}

void CollabEditorOverlay::clearCameraNode(int clientId) {
    auto it = m_cameras.find(clientId);
    if (it == m_cameras.end()) return;
    if (it->second.ghostRoot && it->second.ghostRoot->getParent()) it->second.ghostRoot->removeFromParent();
    if (it->second.trail && it->second.trail->getParent()) it->second.trail->removeFromParent();
    if (it->second.label && it->second.label->getParent()) it->second.label->removeFromParent();
    if (it->second.playBadge && it->second.playBadge->getParent()) it->second.playBadge->removeFromParent();
    m_cameras.erase(it);
}

void CollabEditorOverlay::onPeerCameraCleared(int clientId) {
    clearCameraNode(clientId);
}

void CollabEditorOverlay::rebuildTrail(CameraOverlay& slot, int clientId) {
    if (!slot.trail) return;
    slot.trail->clear();
    auto color = peerColor(clientId);
    size_t n = slot.trailPts.size();
    if (n < 2) return;
    float zoom = overlayZoom();
    for (size_t i = 1; i < n; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(n - 1);
        auto c = drawColor(color, 0.05f + 0.25f * t);
        float r = outlineWidth(zoom, 0.7f + 1.3f * t);
        auto a0 = slot.trailPts[i - 1];
        auto a1 = slot.trailPts[i];
        int steps = 3;
        for (int s = 0; s <= steps; ++s) {
            float u = static_cast<float>(s) / static_cast<float>(steps);
            CCPoint p{a0.x + (a1.x - a0.x) * u, a0.y + (a1.y - a0.y) * u};
            slot.trail->drawDot(p, r, c);
        }
    }
}

void CollabEditorOverlay::drainTrails(float dt) {
    for (auto& [id, cam] : m_cameras) {
        if (cam.trailPts.empty()) continue;
        cam.sinceMove += dt;
        if (cam.sinceMove < kTrailDrainEvery) continue;
        cam.sinceMove = 0.f;
        cam.trailPts.pop_front();
        rebuildTrail(cam, id);
    }
}

void CollabEditorOverlay::updatePresence(float dt) {
    CollabManager::get().updateFollow(dt);

    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || m_cameras.empty()) return;

    float const zoom = std::max(std::abs(objectLayer->getScale()), 0.0001f);
    float const alpha = smoothingAlpha(dt, kCursorSmoothingHalfLife);
    if (alpha <= 0.f) return;

    auto const& peerCams = CollabManager::get().peerCameras();

    for (auto& [id, cam] : m_cameras) {
        if (cam.visible) {
            float const oldX = cam.x;
            float const oldY = cam.y;
            float const dx = cam.targetX - cam.x;
            float const dy = cam.targetY - cam.y;
            float const remainingPx = std::hypot(dx, dy) * zoom;

            if (remainingPx <= kCursorSettleDistancePx) {
                cam.x = cam.targetX;
                cam.y = cam.targetY;
            } else {
                cam.x += dx * alpha;
                cam.y += dy * alpha;
            }

            if (std::hypot(cam.x - oldX, cam.y - oldY) * zoom > 0.01f) {
                cam.sinceMove = 0.f;
            }

            if (cam.trailPts.empty() ||
                std::hypot(cam.x - cam.trailPts.back().x,
                           cam.y - cam.trailPts.back().y) >= kTrailMinDist) {
                cam.trailPts.push_back({cam.x, cam.y});
                while (cam.trailPts.size() > kTrailMaxPts) cam.trailPts.pop_front();
                rebuildTrail(cam, id);
            }
        }

        if (cam.ghostRoot) {
            cam.ghostRoot->setPosition({cam.x, cam.y});
            float const baseScale = cam.customCursor ? 1.f : 0.55f;
            cam.ghostRoot->setScale(baseScale / zoom);
            cam.ghostRoot->setVisible(cam.visible && m_presenceVisible);
        }
        if (cam.trail) cam.trail->setVisible(cam.visible && m_presenceVisible);
        if (cam.label) {
            cam.label->setPosition({cam.x, cam.y + 22.f / zoom});
            cam.label->setScale(std::clamp(0.34f / zoom, 0.08f, 4.f));
            cam.label->setVisible(cam.visible && m_presenceVisible);
        }
        if (cam.playBadge) {
            auto pcIt = peerCams.find(id);
            bool pt = pcIt != peerCams.end() && pcIt->second.playtesting;
            cam.playBadge->setPosition({cam.x, cam.y - 18.f / zoom});
            cam.playBadge->setScale(std::clamp(0.28f / zoom, 0.07f, 3.f));
            cam.playBadge->setVisible(pt && cam.visible && m_presenceVisible);
        }
    }
}

void CollabEditorOverlay::onPeerCamera(int clientId, std::string const& name, float x, float y,
                                       bool visible, PeerAppearance const& appearance) {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || !std::isfinite(x) || !std::isfinite(y)) return;

    auto color = peerColor(clientId);
    bool wantsCustomCursor = customCursorsEnabled() && appearance.hasCustomCursor;
    CameraOverlay* slot = nullptr;
    auto it = m_cameras.find(clientId);
    if (it != m_cameras.end() && it->second.customCursorRequested != wantsCustomCursor) {
        clearCameraNode(clientId);
        it = m_cameras.end();
    }
    if (it != m_cameras.end()) {
        slot = &it->second;
    } else {
        CameraOverlay overlay;
        overlay.customCursorRequested = wantsCustomCursor;
        overlay.x = x;
        overlay.y = y;
        overlay.targetX = x;
        overlay.targetY = y;
        overlay.visible = visible;
        overlay.trail = CCDrawNode::create();
        if (!overlay.trail) return;
        overlay.trail->setZOrder(8840);
        objectLayer->addChild(overlay.trail);

        auto* root = CCNode::create();
        root->setZOrder(8860);
        objectLayer->addChild(root);
        overlay.ghostRoot = root;

        if (wantsCustomCursor) {
            if (auto* cursor = createRemoteCursor(appearance)) {
                root->addChild(cursor, 1);
                overlay.customCursor = true;
            }
        }

        if (!overlay.customCursor) {
            int iconID = appearance.hasIcon ? std::max(1, appearance.iconID) : 1;
            if (auto* player = SimplePlayer::create(iconID)) {
                IconType type = appearance.hasIcon ? peerIconTypeLocal(appearance.iconType) : IconType::Cube;
                if (type != IconType::Cube) player->updatePlayerFrame(iconID, type);
                if (auto* gm = GameManager::get(); appearance.hasIcon && gm) {
                    player->setColor(gm->colorForIdx(std::clamp(appearance.color1, 0, 1000)));
                    player->setSecondColor(gm->colorForIdx(std::clamp(appearance.color2, 0, 1000)));
                    if (appearance.glowEnabled) {
                        player->setGlowOutline(gm->colorForIdx(std::clamp(appearance.glowColor, 0, 1000)));
                    } else {
                        player->disableGlowOutline();
                    }
                } else {
                    player->setColor(color);
                    player->setSecondColor({40, 42, 55});
                    player->disableGlowOutline();
                }
                player->setOpacity(205);
                player->setScale(0.55f);
                player->setPosition({0.f, 0.f});
                root->addChild(player, 1);
            } else {
                auto* dot = CCDrawNode::create();
                dot->drawDot({0.f, 0.f}, 8.f, drawColor(color, 0.9f));
                root->addChild(dot, 1);
            }

            auto* ring = CCDrawNode::create();
            ring->drawDot({0.f, 0.f}, 14.f, drawColor(color, 0.16f));
            root->addChild(ring, 0);
        }

        if (auto* playBadge = CCLabelBMFont::create("PLAY", "goldFont.fnt")) {
            playBadge->setZOrder(8862);
            playBadge->setVisible(false);
            objectLayer->addChild(playBadge);
            overlay.playBadge = playBadge;
        }

        m_cameras[clientId] = std::move(overlay);
        slot = &m_cameras[clientId];
    }

    bool const becameVisible = visible && !slot->visible;
    slot->targetX = x;
    slot->targetY = y;

    auto const win = CCDirector::sharedDirector()->getWinSize();
    float const zoom = std::max(std::abs(objectLayer->getScale()), 0.0001f);
    float const viewportDiagonal = std::hypot(win.width, win.height);
    bool const teleported = std::hypot(x - slot->x, y - slot->y) * zoom >
        viewportDiagonal * kCursorTeleportViewports;

    if (becameVisible || teleported) {
        slot->x = x;
        slot->y = y;
        slot->trailPts.clear();
        if (visible) slot->trailPts.push_back({x, y});
        slot->sinceMove = 0.f;
        rebuildTrail(*slot, clientId);
    }
    if (!visible && slot->visible) {
        slot->trailPts.clear();
        slot->sinceMove = 0.f;
        rebuildTrail(*slot, clientId);
    }
    slot->visible = visible;

    if (slot->ghostRoot) {
        slot->ghostRoot->setPosition({slot->x, slot->y});
        float baseScale = slot->customCursor ? 1.f : 0.55f;
        float sc = zoom > 0.f ? baseScale / zoom : baseScale;
        slot->ghostRoot->setScale(sc);
        slot->ghostRoot->setVisible(visible && m_presenceVisible);
    }
    if (slot->trail) slot->trail->setVisible(visible && m_presenceVisible);

    CCLabelBMFont* label = (slot->label && slot->label->getParent()) ? slot->label.data() : nullptr;
    if (!label) {
        label = CCLabelBMFont::create(name.c_str(), "chatFont.fnt");
        if (label) {
            label->setZOrder(8861);
            objectLayer->addChild(label);
            slot->label = label;
        }
    }
    if (label) {
        if (slot->lastText != name) {
            slot->lastText = name;
            label->setString(name.c_str());
        }
        label->setColor(color);
        label->setOpacity(235);
        label->setScale(zoom > 0.f ? std::clamp(0.34f / zoom, 0.08f, 4.f) : 0.34f);
        label->setPosition({slot->x, slot->y + 22.f / zoom});
        label->setVisible(visible && m_presenceVisible);
    }
}

void CollabEditorOverlay::clearEdgeIndicators() {
    for (auto& [id, ind] : m_edges) {
        if (ind.item && ind.item->getParent()) ind.item->removeFromParent();
    }
    m_edges.clear();
}

void CollabEditorOverlay::updateEdgeIndicators() {
    if (!m_edgeMenu) return;
    auto& mgr = CollabManager::get();
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!m_hudVisible || !m_presenceVisible || !mgr.connected() || !objectLayer) {
        clearEdgeIndicators();
        return;
    }

    auto win = CCDirector::sharedDirector()->getWinSize();
    float minX = 66.f, maxX = win.width - 56.f;
    float minY = 122.f, maxY = win.height - 48.f;
    if (maxX <= minX || maxY <= minY) {
        clearEdgeIndicators();
        return;
    }

    std::unordered_set<int> active;
    for (auto const& [id, cam] : mgr.peerCameras()) {
        auto screen = objectLayer->convertToWorldSpace({cam.x, cam.y});
        if (screen.x >= 8.f && screen.x <= win.width - 8.f &&
            screen.y >= 8.f && screen.y <= win.height - 8.f) {
            continue; // already inside viewport
        }
        active.insert(id);

        float cx = win.width * 0.5f;
        float cy = win.height * 0.5f;
        float dx = screen.x - cx;
        float dy = screen.y - cy;
        if (std::abs(dx) < 1.f && std::abs(dy) < 1.f) dx = 1.f;

        // Ray-box clamp onto safe screen perimeter
        float sx = std::abs(dx) > 0.001f ? ((dx > 0 ? maxX - cx : minX - cx) / dx) : 1e9f;
        float sy = std::abs(dy) > 0.001f ? ((dy > 0 ? maxY - cy : minY - cy) / dy) : 1e9f;
        float t = std::min(std::abs(sx), std::abs(sy));
        float px = std::clamp(cx + dx * t, minX, maxX);
        float py = std::clamp(cy + dy * t, minY, maxY);

        char const* arrow = ">";
        if (std::abs(dx) > std::abs(dy) * 1.4f) arrow = dx > 0 ? ">" : "<";
        else if (std::abs(dy) > std::abs(dx) * 1.4f) arrow = dy > 0 ? "^" : "v";
        else if (dx > 0 && dy > 0) arrow = "^>";
        else if (dx < 0 && dy > 0) arrow = "<^";
        else if (dx > 0 && dy < 0) arrow = "v>";
        else arrow = "<v";

        std::string shortName = cam.name.size() > 8 ? cam.name.substr(0, 7) + "." : cam.name;
        std::string txt = fmt::format("{} {}", arrow, shortName);

        auto it = m_edges.find(id);
        if (it == m_edges.end()) {
            auto color = peerColor(id);
            auto* bg = CCScale9Sprite::create("square02b_001.png");
            bg->setColor({14, 18, 28});
            bg->setOpacity(200);
            bg->setContentSize({74.f, 18.f});

            auto* lbl = CCLabelBMFont::create(txt.c_str(), "chatFont.fnt");
            lbl->setScale(0.38f);
            lbl->setColor(color);
            lbl->setPosition({37.f, 9.f});
            bg->addChild(lbl, 1);

            auto* item = CCMenuItemSpriteExtra::create(
                bg, this, menu_selector(CollabEditorOverlay::onEdgeJump)
            );
            item->setTag(id);
            m_edgeMenu->addChild(item);

            EdgeIndicator ind;
            ind.item = item;
            ind.label = lbl;
            ind.lastText = txt;
            it = m_edges.emplace(id, std::move(ind)).first;
        } else if (it->second.label && it->second.lastText != txt) {
            it->second.lastText = txt;
            it->second.label->setString(txt.c_str());
            if (auto* spr = typeinfo_cast<CCScale9Sprite*>(it->second.item->getNormalImage())) {
                float w = std::clamp(it->second.label->getScaledContentSize().width + 14.f, 44.f, 92.f);
                spr->setContentSize({w, 18.f});
                it->second.item->setContentSize({w, 18.f});
                it->second.label->setPosition({w / 2.f, 9.f});
            }
        }
        if (it->second.item) it->second.item->setPosition({px, py});
    }

    for (auto it = m_edges.begin(); it != m_edges.end();) {
        if (!active.count(it->first)) {
            if (it->second.item && it->second.item->getParent()) it->second.item->removeFromParent();
            it = m_edges.erase(it);
        } else {
            ++it;
        }
    }
}

void CollabEditorOverlay::clearWorkZoneNode(int clientId) {
    auto it = m_workZones.find(clientId);
    if (it == m_workZones.end()) return;
    if (it->second.draw && it->second.draw->getParent()) it->second.draw->removeFromParent();
    if (it->second.label && it->second.label->getParent()) it->second.label->removeFromParent();
    m_workZones.erase(it);
}

void CollabEditorOverlay::onPeerWorkZoneCleared(int clientId) {
    clearWorkZoneNode(clientId);
}

void CollabEditorOverlay::onPeerWorkZone(int clientId, std::string const& name,
                                         float x, float y, float w, float h) {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || w <= 0.f || h <= 0.f) return;

    auto color = peerColor(clientId);
    WorkZoneOverlay* slot = nullptr;
    auto it = m_workZones.find(clientId);
    if (it != m_workZones.end() && it->second.draw && it->second.draw->getParent()) {
        slot = &it->second;
        slot->draw->clear();
    } else {
        clearWorkZoneNode(clientId);
        WorkZoneOverlay z;
        z.draw = CCDrawNode::create();
        if (!z.draw) return;
        z.draw->setZOrder(8830);
        z.draw->setVisible(m_presenceVisible);
        objectLayer->addChild(z.draw);
        m_workZones[clientId] = std::move(z);
        slot = &m_workZones[clientId];
    }

    ccColor4F border = drawColor(color, 0.55f);
    ccColor4F fill = drawColor(color, 0.025f);
    float zoom = overlayZoom();
    slot->draw->drawRect(CCRect{x, y, w, h}, fill, outlineWidth(zoom, 1.2f), border,
                         BorderAlignment::Inside);

    CCLabelBMFont* label = (slot->label && slot->label->getParent()) ? slot->label.data() : nullptr;
    if (!label) {
        label = CCLabelBMFont::create("", "chatFont.fnt");
        if (label) {
            label->setZOrder(8831);
            label->setAnchorPoint({0.f, 1.f});
            objectLayer->addChild(label);
            slot->label = label;
        }
    }
    if (label) {
        auto text = fmt::format(fmt::runtime(tx("{} - zona", "{} - zone")), name);
        if (slot->lastText != text) {
            slot->lastText = text;
            label->setString(text.c_str());
        }
        label->setColor(color);
        label->setOpacity(150);
        label->setScale(zoom > 0.f ? std::clamp(0.32f / zoom, 0.07f, 3.5f) : 0.32f);
        label->setPosition({x + 4.f, y + h - 4.f});
        label->setVisible(m_presenceVisible);
    }
}

void CollabEditorOverlay::onPeerPing(int clientId, std::string const& name, float x, float y) {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || !m_presenceVisible) return;
    auto color = peerColor(clientId);
    float zoom = overlayZoom();
    float base = zoom > 0.f ? 1.f / zoom : 1.f;

    if (auto* ring = CCDrawNode::create()) {
        ring->setZOrder(9005);
        ring->setPosition({x, y});
        ring->setScale(base);
        objectLayer->addChild(ring);
        ring->drawDot({0.f, 0.f}, 6.f, drawColor(color, 0.9f));
        ring->drawCircle({0.f, 0.f}, 20.f, drawColor(color, 0.f), 2.f, drawColor(color, 0.85f), 28);
        ring->runAction(CCSequence::create(
            CCScaleTo::create(0.65f, base * 2.6f),
            CCCallFunc::create(ring, callfunc_selector(CCNode::removeFromParent)),
            nullptr
        ));
    }
    if (auto* label = CCLabelBMFont::create(
            fmt::format(fmt::runtime(tx("{} - mira aqui", "{} - look here")), name).c_str(), "chatFont.fnt")) {
        label->setZOrder(9006);
        label->setColor(color);
        label->setPosition({x, y + 28.f / zoom});
        label->setScale(zoom > 0.f ? std::clamp(0.4f / zoom, 0.1f, 4.f) : 0.4f);
        objectLayer->addChild(label);
        label->runAction(CCSequence::create(
            CCDelayTime::create(1.8f),
            CCFadeOut::create(0.7f),
            CCCallFunc::create(label, callfunc_selector(CCNode::removeFromParent)),
            nullptr
        ));
    }
}

void CollabEditorOverlay::redrawHeatmap() {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || !m_presenceVisible) return;

    auto samples = CollabManager::get().heatmapSamples(100);
    if (samples.empty()) {
        if (m_heatDraw && !m_heatDrawnEmpty) {
            m_heatDraw->clear();
            m_heatDrawnEmpty = true;
        }
        return;
    }

    if (!m_heatDraw || !m_heatDraw->getParent()) {
        m_heatDraw = CCDrawNode::create();
        if (!m_heatDraw) return;
        m_heatDraw->setZOrder(8820);
        objectLayer->addChild(m_heatDraw);
    }
    m_heatDraw->clear();
    m_heatDrawnEmpty = false;
    for (auto const& s : samples) {
        float t = s.intensity;
        ccColor3B warm{
            255,
            static_cast<GLubyte>(std::clamp(250.f - t * 120.f, 90.f, 255.f)),
            static_cast<GLubyte>(std::clamp(110.f * (1.f - t), 0.f, 110.f)),
        };
        m_heatDraw->drawDot({s.x, s.y}, 10.f + 20.f * t, drawColor(warm, 0.04f + 0.1f * t));
    }
}

float CollabEditorOverlay::overlayZoom() const {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    float zoom = objectLayer ? objectLayer->getScale() : 1.f;
    return zoom > 0.f ? zoom : 1.f;
}

void CollabEditorOverlay::layoutHudBar() {
    m_hudWin = CCDirector::sharedDirector()->getWinSize();
    float cx = m_hudWin.width * 0.5f;
    float dockY = m_hudWin.height - kDockTopMargin;

    if (m_dockRoot) m_dockRoot->setPosition({cx, dockY});
    if (m_statusBg) m_statusBg->setPosition({cx, m_showDock ? (dockY - 22.f) : dockY});
    if (m_toastLayer) m_toastLayer->setContentSize(m_hudWin);
    if (m_voiceLayer) m_voiceLayer->setContentSize(m_hudWin);
    if (m_edgeMenu) m_edgeMenu->setContentSize(m_hudWin);
    layoutVoiceChips();
}

void CollabEditorOverlay::applyVisibility() {
    auto& mgr = CollabManager::get();
    bool const playing = m_editor && m_editor->m_playbackMode == PlaybackMode::Playing;
    bool const show = !m_editorUiHidden && !playing;
    bool const showPresence = show && mgr.presenceVisible();

    if (m_dockRoot) m_dockRoot->setVisible(show && m_builtConnected && m_showDock);

    if (show != m_hudVisible || showPresence != m_presenceVisible) {
        m_hudVisible = show;
        m_presenceVisible = showPresence;

        if (m_toastLayer) m_toastLayer->setVisible(show);
        if (m_voiceLayer) m_voiceLayer->setVisible(show);
        if (m_edgeMenu) m_edgeMenu->setVisible(showPresence);
        if (m_statusBg && !show) m_statusBg->setVisible(false);

        if (!showPresence) {
            for (auto& [id, tag] : m_tags) {
                if (tag) tag->setVisible(false);
            }
        }
        for (auto& [id, sel] : m_selections) {
            if (sel.draw) sel.draw->setVisible(showPresence);
            if (sel.label) sel.label->setVisible(showPresence);
        }
        for (auto& [id, cam] : m_cameras) {
            if (cam.ghostRoot) cam.ghostRoot->setVisible(showPresence && cam.visible);
            if (cam.trail) cam.trail->setVisible(showPresence && cam.visible);
            if (cam.label) cam.label->setVisible(showPresence && cam.visible);
            if (cam.playBadge) cam.playBadge->setVisible(showPresence && cam.visible);
        }
        for (auto& [id, zone] : m_workZones) {
            if (zone.draw) zone.draw->setVisible(showPresence);
            if (zone.label) zone.label->setVisible(showPresence);
        }
        if (m_heatDraw) m_heatDraw->setVisible(showPresence);
    }
}

void CollabEditorOverlay::updateStatusBanner() {
    if (!m_statusBg || !m_statusBanner) return;
    auto& mgr = CollabManager::get();
    auto st = static_cast<int>(mgr.state());
    bool recovering = mgr.isRecovering();
    auto kind = mgr.statusKind();
    std::string status = mgr.status();

    bool showStrictLayer = mgr.connected() && mgr.permissions().strictLayers;
    bool show = recovering ||
                st == static_cast<int>(ConnState::Connecting) ||
                kind == StatusKind::Syncing ||
                kind == StatusKind::Warning ||
                kind == StatusKind::Error ||
                kind == StatusKind::LiveFollow ||
                showStrictLayer;

    if (!show) {
        if (m_statusBg->isVisible()) m_statusBg->setVisible(false);
        m_lastConnState = st;
        m_lastRecovering = recovering;
        m_lastStatus.clear();
        return;
    }

    std::string text;
    if (recovering) {
        text = tx("Reconectando a la sala...", "Reconnecting to room...");
    } else if (mgr.followClientId() > 0) {
        text = status + tx("  (Esc para soltar)", "  (Esc to stop)");
    } else if (kind == StatusKind::Syncing || kind == StatusKind::Warning ||
               kind == StatusKind::Error || st == static_cast<int>(ConnState::Connecting)) {
        text = status.empty() ? std::string(tx("Conectando...", "Connecting...")) : status;
    } else if (showStrictLayer) {
        int curLayer = mgr.currentLayer();
        int owner = curLayer >= 0 ? mgr.layerOwner(curLayer) : 0;
        std::string ownerText = owner == 0
            ? std::string(tx("Libre", "Free"))
            : (owner == mgr.clientId() ? std::string(tx("Tuya", "Yours")) : mgr.peerName(owner));
        text = fmt::format("Layer {}: {}", curLayer, ownerText);
    }

    if (text.empty()) {
        m_statusBg->setVisible(false);
        return;
    }

    if (st == m_lastConnState && recovering == m_lastRecovering && text == m_lastStatus &&
        m_statusBg->isVisible()) {
        return;
    }
    m_lastConnState = st;
    m_lastRecovering = recovering;
    m_lastStatus = text;

    ccColor3B bgColor{14, 18, 28};
    if (kind == StatusKind::Warning) bgColor = {58, 42, 14};
    else if (kind == StatusKind::Error) bgColor = {64, 18, 22};
    else if (kind == StatusKind::LiveFollow) bgColor = {14, 46, 36};
    else if (kind == StatusKind::Syncing || recovering) bgColor = {16, 36, 56};
    m_statusBg->setColor(bgColor);

    m_statusBanner->setString(text.c_str());
    m_statusBanner->limitLabelWidth(240.f, 0.42f, 0.2f);
    float w = std::max(100.f, m_statusBanner->getScaledContentSize().width + 18.f);
    m_statusBg->setContentSize({w, kStatusPillH});
    m_statusBanner->setPosition({w / 2.f, kStatusPillH / 2.f});
    m_statusBg->setVisible(true);
    layoutVoiceChips();
}

void CollabEditorOverlay::refresh(float dt) {
    if (dt <= 0.f) dt = 0.1f;
    bool wantDock = Mod::get()->getSettingValue<bool>("collab-show-dock");
    if (wantDock != m_showDock) {
        m_showDock = wantDock;
        layoutHudBar();
    }
    updateDockState();
    applyVisibility();
    sweepFlashes(dt);
    drainTrails(dt);
    updateEdgeIndicators();
    if (!m_hudVisible) return;

    if (!m_hudWin.equals(CCDirector::sharedDirector()->getWinSize())) {
        layoutHudBar();
    }
    updateStatusBanner();

    m_heatRedrawAge += dt;
    if (m_heatRedrawAge >= kHeatRedrawEvery) {
        m_heatRedrawAge = 0.f;
        redrawHeatmap();
    }

    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (objectLayer) {
        float zoom = objectLayer->getScale();
        if (zoom > 0.f && std::abs(zoom - m_lastOverlayZoom) > 0.0001f) {
            m_lastOverlayZoom = zoom;
            float scale = std::clamp(kTagBaseScale / zoom, 0.1f, 6.f);
            for (auto& [id, tag] : m_tags) {
                if (tag && tag->getParent() && tag->isVisible()) tag->setScale(scale);
            }
            float camScale = std::clamp(0.34f / zoom, 0.08f, 4.f);
            for (auto& [id, cam] : m_cameras) {
                if (cam.label && cam.label->getParent() && cam.label->isVisible()) {
                    cam.label->setScale(camScale);
                    cam.label->setPosition({cam.x, cam.y + 22.f / zoom});
                }
                if (cam.playBadge && cam.playBadge->getParent() && cam.playBadge->isVisible()) {
                    cam.playBadge->setScale(std::clamp(0.28f / zoom, 0.07f, 3.f));
                    cam.playBadge->setPosition({cam.x, cam.y - 18.f / zoom});
                }
                if (cam.ghostRoot && cam.ghostRoot->getParent()) {
                    float const baseScale = cam.customCursor ? 1.f : 0.55f;
                    cam.ghostRoot->setScale(baseScale / zoom);
                }
            }
            float selScale = std::clamp(0.4f / zoom, 0.08f, 5.f);
            for (auto& [id, sel] : m_selections) {
                if (sel.label && sel.label->getParent() && sel.label->isVisible()) {
                    sel.label->setScale(selScale);
                }
            }
            float zoneScale = std::clamp(0.32f / zoom, 0.07f, 3.5f);
            for (auto& [id, zone] : m_workZones) {
                if (zone.label && zone.label->getParent() && zone.label->isVisible()) {
                    zone.label->setScale(zoneScale);
                }
            }
            if (m_lastGeometryZoom <= 0.f ||
                std::abs(zoom - m_lastGeometryZoom) / m_lastGeometryZoom > 0.05f) {
                m_lastGeometryZoom = zoom;
                for (auto& [id, cam] : m_cameras) rebuildTrail(cam, id);
                auto& mgr = CollabManager::get();
                float selWidth = outlineWidth(zoom, 1.6f);
                for (auto const& [id, sel] : mgr.peerSelections()) {
                    auto sIt = m_selections.find(id);
                    if (sIt != m_selections.end() && sIt->second.draw && sIt->second.draw->getParent()) {
                        sIt->second.draw->clear();
                        auto border = drawColor(peerColor(id), 0.9f);
                        auto fill = drawColor(peerColor(id), 0.07f);
                        for (auto const& r : sel.rects) {
                            sIt->second.draw->drawRect(r, fill, selWidth, border, BorderAlignment::Inside);
                        }
                    }
                }
                float zoneWidth = outlineWidth(zoom, 1.2f);
                for (auto const& [id, zone] : mgr.peerWorkZones()) {
                    auto zIt = m_workZones.find(id);
                    if (zIt != m_workZones.end() && zIt->second.draw && zIt->second.draw->getParent()) {
                        zIt->second.draw->clear();
                        zIt->second.draw->drawRect(CCRect{zone.x, zone.y, zone.w, zone.h},
                            drawColor(peerColor(id), 0.025f), zoneWidth, drawColor(peerColor(id), 0.55f), BorderAlignment::Inside);
                    }
                }
            }
        }
    }
}

void CollabEditorOverlay::onRemoteEdit(int clientId, std::string const& name, CCPoint worldPos, bool isDelete) {
    auto* objectLayer = m_editor ? m_editor->m_objectLayer : nullptr;
    if (!objectLayer || !m_presenceVisible) return;

    auto color = peerColor(clientId);
    ccColor3B flashColor = isDelete ? ccColor3B{255, 70, 70} : color;

    if (m_flashes.size() < kMaxConcurrentFlashes) {
        auto const win = CCDirector::sharedDirector()->getWinSize();
        auto const screenPos = objectLayer->convertToWorldSpace(worldPos);
        bool nearView = screenPos.x >= -win.width * 0.35f && screenPos.x <= win.width * 1.35f &&
                        screenPos.y >= -win.height * 0.35f && screenPos.y <= win.height * 1.35f;
        if (nearView) {
            if (auto* flash = CCSprite::create("square02b_001.png")) {
                flash->setPosition(worldPos);
                flash->setScale(0.36f);
                flash->setColor(flashColor);
                flash->setOpacity(115);
                flash->setZOrder(9000);
                objectLayer->addChild(flash);
                flash->runAction(CCSequence::create(
                    CCSpawn::create(
                        CCFadeOut::create(kFlashLife),
                        CCEaseOut::create(CCScaleTo::create(kFlashLife, 0.56f), 2.f),
                        nullptr
                    ),
                    CCCallFunc::create(flash, callfunc_selector(CCNode::removeFromParent)),
                    nullptr
                ));
                m_flashes.push_back({flash, 0.f});
            }
        }
    }

    auto it = m_tags.find(clientId);
    CCLabelBMFont* tag = (it != m_tags.end()) ? it->second.data() : nullptr;
    if (!tag || !tag->getParent()) {
        tag = CCLabelBMFont::create(name.c_str(), "chatFont.fnt");
        if (!tag) return;
        tag->setZOrder(9500);
        objectLayer->addChild(tag);
        m_tags[clientId] = tag;
        m_tagTexts[clientId] = name;
    } else if (m_tagTexts[clientId] != name) {
        m_tagTexts[clientId] = name;
        tag->setString(name.c_str());
    }
    float zoom = overlayZoom();
    tag->setColor(color);
    tag->setPosition(worldPos + CCPoint{0.f, 14.f / zoom});
    tag->setScale(std::clamp(kTagBaseScale / zoom, 0.1f, 6.f));
    tag->setVisible(true);
    tag->stopAllActions();
    tag->setOpacity(255);
    tag->runAction(CCSequence::create(
        CCDelayTime::create(1.4f),
        CCFadeOut::create(0.7f),
        CCHide::create(),
        nullptr
    ));
}

void CollabEditorOverlay::sweepFlashes(float dt) {
    for (size_t i = 0; i < m_flashes.size();) {
        auto& flash = m_flashes[i];
        flash.age += dt;
        auto* node = flash.node.data();
        bool done = !node || !node->getParent() || flash.age > kFlashLife * 2.f;
        if (done) {
            if (node && node->getParent()) node->removeFromParent();
            m_flashes.erase(m_flashes.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

void CollabEditorOverlay::onChat(ChatMessage const& msg) {
    showToast(msg);
}

CCNode* CollabEditorOverlay::buildToast(ChatMessage const& msg) {
    auto* content = buildChatLine(msg, 0.46f, 174.f);
    if (!content) return nullptr;

    float cw = content->getContentSize().width * content->getScaleX();
    float ch = content->getContentSize().height * content->getScaleY();
    cw = std::clamp(cw, 44.f, 178.f);

    float w = cw + 18.f;
    float h = std::max(ch + 10.f, 20.f);

    auto* toast = CCNode::create();
    toast->setAnchorPoint({0.5f, 0.5f});
    toast->setContentSize({w, h});

    auto* bg = CCScale9Sprite::create("square02b_001.png");
    bg->setContentSize({w, h});
    bg->setPosition({w / 2.f, h / 2.f});
    bg->setColor({12, 14, 22});
    bg->setOpacity(205);
    toast->addChild(bg);

    content->setAnchorPoint({0.5f, 0.5f});
    content->setPosition({w / 2.f, h / 2.f});
    toast->addChild(content);

    return toast;
}

void CollabEditorOverlay::showToast(ChatMessage const& msg) {
    if (!m_toastLayer || !m_hudVisible) return;

    auto* toast = buildToast(msg);
    if (!toast) return;

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    toast->setPosition({
        winSize.width + toast->getContentSize().width / 2.f + 12.f,
        winSize.height - kToastTopMargin - toast->getContentSize().height / 2.f,
    });
    m_toastLayer->addChild(toast);
    m_toasts.emplace_back(toast);
    fadeInTree(toast, kToastEnter * 0.75f);

    while (static_cast<int>(m_toasts.size()) > kMaxToasts) {
        dismissToast(m_toasts.front());
    }

    layoutToasts();

    toast->runAction(CCSequence::create(
        CCDelayTime::create(kToastEnter + kToastHold),
        CCCallFuncO::create(this, callfuncO_selector(CollabEditorOverlay::onToastExpired), toast),
        nullptr
    ));
}

void CollabEditorOverlay::layoutToasts() {
    auto winSize = CCDirector::sharedDirector()->getWinSize();

    float y = winSize.height - kToastTopMargin;
    for (int p = static_cast<int>(m_toasts.size()) - 1; p >= 0; --p) {
        auto* toast = m_toasts[p].data();
        if (!toast) continue;
        float w = toast->getContentSize().width;
        float h = toast->getContentSize().height;
        CCPoint target{winSize.width - kToastRightMargin - w / 2.f, y - h / 2.f};
        y -= h + kToastGap;

        toast->stopActionByTag(kToastMoveTag);
        auto* move = CCEaseOut::create(CCMoveTo::create(kToastEnter, target), 3.f);
        move->setTag(kToastMoveTag);
        toast->runAction(move);
    }
}

void CollabEditorOverlay::onToastExpired(CCObject* sender) {
    dismissToast(typeinfo_cast<CCNode*>(sender));
}

void CollabEditorOverlay::dismissToast(CCNode* toast) {
    if (!toast) return;
    auto it = std::find_if(m_toasts.begin(), m_toasts.end(),
        [toast](geode::Ref<CCNode> const& r) { return r.data() == toast; });
    if (it == m_toasts.end()) return;
    m_toasts.erase(it);

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    toast->stopAllActions();
    fadeOutTree(toast, kToastExit);
    float outX = winSize.width + toast->getContentSize().width / 2.f + 16.f;
    toast->runAction(CCSequence::create(
        CCEaseIn::create(CCMoveTo::create(kToastExit, {outX, toast->getPositionY()}), 2.f),
        CCCallFunc::create(toast, callfunc_selector(CCNode::removeFromParent)),
        nullptr
    ));

    layoutToasts();
}

void CollabEditorOverlay::buildVoiceChip(int clientId, std::string const& name, VoiceChip& chip) {
    auto* nameLabel = CCLabelBMFont::create(name.c_str(), "chatFont.fnt");
    nameLabel->setScale(0.38f);
    nameLabel->limitLabelWidth(76.f, 0.38f, 0.15f);
    float nameW = nameLabel->getContentSize().width * nameLabel->getScale();

    constexpr float kTextX = 24.f;
    float barW = std::max(nameW, 34.f);
    float w = kTextX + barW + 8.f;
    float h = kChipHeight;

    auto* root = CCNode::create();
    root->setContentSize({w, h});
    root->setAnchorPoint({0.5f, 0.5f});

    auto* bg = CCScale9Sprite::create("square02b_001.png");
    bg->setContentSize({w, h});
    bg->setColor({10, 12, 20});
    bg->setOpacity(190);
    bg->setPosition({w / 2.f, h / 2.f});
    root->addChild(bg);

    auto color = clientId == 0 ? ccColor3B{140, 255, 140} : peerColor(clientId);

    auto* dot = CCDrawNode::create();
    dot->drawDot({0.f, 0.f}, 7.f, ccColor4F{color.r / 255.f, color.g / 255.f, color.b / 255.f, 1.f});
    dot->setPosition({12.f, h / 2.f});
    root->addChild(dot, 1);

    char initial = '?';
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            initial = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            break;
        }
    }
    auto* letter = CCLabelBMFont::create(std::string(1, initial).c_str(), "bigFont.fnt");
    letter->setScale(0.26f);
    letter->setColor({20, 22, 30});
    letter->setPosition({12.f, h / 2.f + 0.5f});
    root->addChild(letter, 2);

    nameLabel->setAnchorPoint({0.f, 1.f});
    nameLabel->setPosition({kTextX, h - 3.f});
    root->addChild(nameLabel, 1);

    auto* track = CCLayerColor::create({0, 0, 0, 130}, barW, 3.f);
    track->ignoreAnchorPointForPosition(false);
    track->setAnchorPoint({0.f, 0.f});
    track->setPosition({kTextX, 4.f});
    root->addChild(track, 1);

    auto* fill = CCLayerColor::create({color.r, color.g, color.b, 255}, barW, 3.f);
    fill->ignoreAnchorPointForPosition(false);
    fill->setAnchorPoint({0.f, 0.f});
    fill->setPosition({kTextX, 4.f});
    fill->setScaleX(0.f);
    root->addChild(fill, 2);

    chip.root = root;
    chip.barFill = fill;
    chip.width = w;
}

void CollabEditorOverlay::updateVoice(float dt) {
    if (!m_voiceLayer) return;
    auto& voice = CollabVoice::get();

    std::vector<SpeakingInfo> want;
    if (CollabManager::get().connected()) {
        want = voice.speakingNow();
        if (voice.transmitting()) want.push_back({0, tx("Tu", "You"), voice.localLevel()});
    }

    bool changed = false;
    std::unordered_set<int> active;
    for (auto const& s : want) {
        active.insert(s.clientId);
        auto it = m_voiceChips.find(s.clientId);
        if (it == m_voiceChips.end()) {
            VoiceChip chip;
            buildVoiceChip(s.clientId, s.name, chip);
            chip.root->setScale(0.6f);
            chip.root->setVisible(false);
            m_voiceLayer->addChild(chip.root);
            it = m_voiceChips.emplace(s.clientId, std::move(chip)).first;
            changed = true;
        }
        it->second.target = std::clamp(s.level, 0.f, 1.f);
        it->second.silent = 0.f;
    }

    for (auto it = m_voiceChips.begin(); it != m_voiceChips.end();) {
        auto& chip = it->second;
        if (!active.count(it->first)) {
            chip.target = 0.f;
            chip.silent += dt;
            if (chip.silent > 0.6f) {
                auto* node = chip.root.data();
                node->stopAllActions();
                node->runAction(CCSequence::create(
                    CCEaseIn::create(CCScaleTo::create(0.18f, 0.f), 2.f),
                    CCCallFunc::create(node, callfunc_selector(CCNode::removeFromParent)),
                    nullptr
                ));
                it = m_voiceChips.erase(it);
                changed = true;
                continue;
            }
        }
        float k = chip.target > chip.shown ? 16.f : 6.f;
        chip.shown += (chip.target - chip.shown) * std::min(1.f, k * dt);
        if (chip.barFill) chip.barFill->setScaleX(std::clamp(chip.shown, 0.f, 1.f));
        ++it;
    }

    if (changed) layoutVoiceChips();
}

void CollabEditorOverlay::layoutVoiceChips() {
    if (m_voiceChips.empty()) return;

    std::vector<int> ids;
    ids.reserve(m_voiceChips.size());
    float totalW = 0.f;
    for (auto const& [id, chip] : m_voiceChips) {
        ids.push_back(id);
        totalW += chip.width;
    }
    if (ids.size() > 1) totalW += kChipGap * static_cast<float>(ids.size() - 1);
    std::sort(ids.begin(), ids.end());

    auto win = CCDirector::sharedDirector()->getWinSize();
    float x = (win.width - totalW) * 0.5f;
    bool statusShown = m_statusBg && m_statusBg->isVisible();
    float y = win.height - kDockTopMargin - (statusShown ? 44.f : 24.f);

    for (int id : ids) {
        auto& chip = m_voiceChips[id];
        float cx = x + chip.width / 2.f;
        x += chip.width + kChipGap;

        auto* node = chip.root.data();
        if (!chip.placed) {
            chip.placed = true;
            node->setPosition({cx, y});
            node->setVisible(true);
            node->runAction(CCEaseBackOut::create(CCScaleTo::create(0.22f, 1.f)));
        } else {
            node->stopActionByTag(kChipMoveTag);
            auto* move = CCEaseOut::create(CCMoveTo::create(0.2f, {cx, y}), 2.5f);
            move->setTag(kChipMoveTag);
            node->runAction(move);
        }
    }
}

} // namespace paimon::collab
