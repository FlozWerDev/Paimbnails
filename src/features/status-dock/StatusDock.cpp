#include "StatusDock.hpp"

#include "DeviceStatus.hpp"
#include "QuickInbox.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../ui/PaimonUI.hpp"
#include "../../utils/GeodeTextInputSafe.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/PaimonDrawNode.hpp"
#include "../../utils/SafeNodeHandle.hpp"
#include "../../utils/SpriteHelper.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace geode::prelude;
using namespace paimon::statusdock;

namespace {

// ---- layout (panel space, origin bottom-left) ---------------------------------------------
// GD's window is 320 points tall, so the whole dock (pill + panel) is kept near that height.
constexpr float kPillH = 28.f;
constexpr float kPanelW = 276.f;
constexpr float kPanelH = 300.f;
constexpr float kPad = 10.f;
constexpr float kInnerW = kPanelW - kPad * 2.f;

constexpr float kHeaderY = kPanelH - 19.f;
constexpr float kVolTop = kPanelH - 34.f;
constexpr float kVolRowH = 25.f;
constexpr float kVolH = kVolRowH * 3.f + 6.f;
constexpr float kTabsH = 22.f;
constexpr float kTabsY = kVolTop - kVolH - 6.f - kTabsH * 0.5f;
constexpr float kTabsW = 196.f;
constexpr float kTabW = kTabsW / 3.f;
constexpr int kRowsPerPage = 4;
constexpr float kRowH = 21.f;
constexpr float kListTop = kTabsY - kTabsH * 0.5f - 5.f;
constexpr float kListH = kRowH * kRowsPerPage;
constexpr float kListBottom = kListTop - kListH;
constexpr float kDetailH = 30.f;
constexpr float kDetailTop = kListBottom - 5.f;
constexpr float kInputY = 18.f;

// ---- palette: Paimbnails popup system (GD brown) + accents --------------------------------
constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark{161, 88, 44, 255};
constexpr ccColor4B kRowLight{194, 114, 62, 255};
constexpr ccColor3B kCPColor{95, 230, 255};
constexpr ccColor3B kZeroColor{255, 230, 200};
constexpr ccColor3B kGold{255, 214, 90};

// seconds between automatic inbox refreshes (closed dock / open dock)
constexpr double kIdleRefresh = 120.0;
constexpr double kOpenRefresh = 45.0;

char const* tx(char const* es, char const* en) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH ? es : en;
}

float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

float easeOutBack(float t) {
    t = clamp01(t);
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.f;
    float const u = t - 1.f;
    return 1.f + c3 * u * u * u + c1 * u * u;
}

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// last automatic refresh, shared by every dock instance so menu re-entries do not spam GD.
double& lastAutoRefresh() {
    static double value = -1e9;
    return value;
}

// level a channel returns to when it is unmuted (sfx, music, system).
float& restoreLevel(int index) {
    static float levels[3] = {0.f, 0.f, 0.f};
    return levels[std::clamp(index, 0, 2)];
}

bool insideNode(CCNode* node, CCPoint const& world) {
    if (!node || !node->isVisible() || !node->getParent()) return false;
    CCRect box = node->boundingBox();
    CCPoint origin = node->getParent()->convertToWorldSpace(box.origin);
    CCPoint corner = node->getParent()->convertToWorldSpace(box.origin + ccp(box.size.width, box.size.height));
    CCRect worldBox(
        std::min(origin.x, corner.x),
        std::min(origin.y, corner.y),
        std::abs(corner.x - origin.x),
        std::abs(corner.y - origin.y)
    );
    return worldBox.containsPoint(world);
}

CCMenu* makeMenu(CCNode* parent, int z) {
    auto* menu = CCMenu::create();
    menu->ignoreAnchorPointForPosition(false);
    menu->setAnchorPoint({0.f, 0.f});
    menu->setContentSize({kPanelW, kPanelH});
    menu->setPosition({0.f, 0.f});
    menu->setTouchPriority(-220);
    if (parent) parent->addChild(menu, z);
    return menu;
}

// GD sheet frame or mod resource file ("..."_spr), whichever resolves.
CCSprite* loadImage(char const* name) {
    if (!name || !name[0]) return nullptr;
    if (auto* sprite = paimon::SpriteHelper::safeCreateWithFrameName(name)) return sprite;
    return paimon::SpriteHelper::safeCreate(name);
}

// primary art with a GD fallback; scaled so its longest side is `fit` points.
CCSprite* icon(char const* primary, char const* fallback, float fit) {
    auto* sprite = loadImage(primary);
    if (!sprite) sprite = loadImage(fallback);
    if (!sprite) return nullptr;
    float const maxDim = std::max(sprite->getContentSize().width, sprite->getContentSize().height);
    if (maxDim > 0.f) sprite->setScale(fit / maxDim);
    return sprite;
}

void fitIcon(CCSprite* sprite, float fit) {
    if (!sprite) return;
    float const maxDim = std::max(sprite->getContentSize().width, sprite->getContentSize().height);
    if (maxDim > 0.f) sprite->setScale(fit / maxDim);
}

bool swapFrame(CCSprite* sprite, char const* name) {
    if (!sprite || !name) return false;
    auto* frame = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(name);
    if (frame && !frame->isUsingFallback()) {
        sprite->setDisplayFrame(frame);
        return true;
    }
    auto* probe = paimon::SpriteHelper::safeCreate(name);
    if (!probe || !probe->getTexture()) return false;
    sprite->setTexture(probe->getTexture());
    sprite->setTextureRect(probe->getTextureRect(), false, probe->getContentSize());
    return true;
}

NineSlice* slice(char const* file, CCSize const& size, float multiplier = 0.5f) {
    auto* node = NineSlice::create(file);
    if (!node) return nullptr;
    node->setScaleMultiplier(multiplier);
    node->setContentSize(size);
    return node;
}

void pop(CCNode* node, float from, float to, float duration = 0.32f) {
    if (!node) return;
    node->stopActionByTag(77);
    node->setScale(from);
    auto* action = CCEaseElasticOut::create(CCScaleTo::create(duration, to), 0.45f);
    action->setTag(77);
    node->runAction(action);
}

void wiggle(CCNode* node, float degrees) {
    if (!node) return;
    node->stopActionByTag(78);
    node->setRotation(0.f);
    auto* action = CCSequence::create(
        CCEaseSineOut::create(CCRotateTo::create(0.07f, degrees)),
        CCEaseSineInOut::create(CCRotateTo::create(0.12f, -degrees * 0.8f)),
        CCEaseSineInOut::create(CCRotateTo::create(0.10f, degrees * 0.45f)),
        CCEaseSineInOut::create(CCRotateTo::create(0.09f, -degrees * 0.2f)),
        CCEaseSineOut::create(CCRotateTo::create(0.08f, 0.f)),
        nullptr
    );
    action->setTag(78);
    node->runAction(action);
}

// ---- audio --------------------------------------------------------------------------------

float musicLevel() {
    auto* engine = FMODAudioEngine::sharedEngine();
    return engine ? clamp01(engine->m_musicVolume) : 0.f;
}

float sfxLevel() {
    auto* engine = FMODAudioEngine::sharedEngine();
    return engine ? clamp01(engine->m_sfxVolume) : 0.f;
}

void writeMusic(float value) {
    value = clamp01(value);
    if (auto* engine = FMODAudioEngine::sharedEngine()) {
        engine->m_musicVolume = value;
        engine->setBackgroundMusicVolume(value);
        if (engine->m_backgroundMusicChannel) engine->m_backgroundMusicChannel->setVolume(value);
    }
    if (auto* gm = GameManager::sharedState()) gm->m_bgVolume = value;
}

void writeSfx(float value) {
    value = clamp01(value);
    if (auto* engine = FMODAudioEngine::sharedEngine()) {
        engine->m_sfxVolume = value;
        engine->setEffectsVolume(value);
    }
    if (auto* gm = GameManager::sharedState()) gm->m_sfxVolume = value;
}

// ---- pill glyphs --------------------------------------------------------------------------

class WifiGlyph : public CCNode {
public:
    static WifiGlyph* create() {
        auto* node = new WifiGlyph();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        delete node;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        setContentSize({20.f, 16.f});
        m_draw = PaimonDrawNode::create();
        if (m_draw) addChild(m_draw);
        redraw();
        return true;
    }

    void setBars(int bars, bool known) {
        bars = std::clamp(bars, 0, 3);
        if (bars == m_bars && known == m_known) return;
        bool const gained = known && bars > m_bars && m_bars >= 0;
        m_bars = bars;
        m_known = known;
        redraw();
        if (gained) pop(this, 1.25f, 1.f);
    }

    // unknown radio: a sweeping "searching" bar instead of a frozen empty icon.
    void tick(float time) {
        if (m_known) return;
        int const sweep = static_cast<int>(time * 2.6f) % 4;
        if (sweep == m_sweep) return;
        m_sweep = sweep;
        redraw();
    }

private:
    void arc(CCPoint const& center, float radius, ccColor4F const& color, float thickness) {
        if (!m_draw) return;
        constexpr int kSteps = 8;
        float const a0 = 0.62f;
        float const a1 = 2.52f;
        for (int i = 0; i < kSteps; ++i) {
            float const t0 = a0 + (a1 - a0) * (static_cast<float>(i) / kSteps);
            float const t1 = a0 + (a1 - a0) * (static_cast<float>(i + 1) / kSteps);
            m_draw->drawSegment(
                center + ccp(std::cos(t0) * radius, std::sin(t0) * radius),
                center + ccp(std::cos(t1) * radius, std::sin(t1) * radius),
                thickness, color
            );
        }
    }

    void redraw() {
        if (!m_draw) return;
        m_draw->clear();
        CCPoint const center{10.f, 2.6f};
        ccColor4F const lit = m_known && m_bars == 0
            ? ccColor4F{1.f, 0.42f, 0.4f, 1.f}
            : ccColor4F{1.f, 1.f, 1.f, 1.f};
        ccColor4F const dim{1.f, 1.f, 1.f, 0.25f};
        ccColor4F const ink{0.f, 0.f, 0.f, 0.9f};
        m_draw->drawDot(center, 2.f, ink);
        m_draw->drawDot(center, 1.25f, m_known && m_bars == 0 ? lit : ccColor4F{1.f, 1.f, 1.f, 1.f});
        float const radii[] = {4.6f, 7.6f, 10.6f};
        for (int i = 0; i < 3; ++i) {
            bool on = m_known ? m_bars > i : m_sweep == i + 1;
            arc(center, radii[i], ink, 1.45f);
            arc(center, radii[i], on ? lit : dim, 0.8f);
        }
    }

    PaimonDrawNode* m_draw = nullptr;
    int m_bars = -1;
    int m_sweep = 0;
    bool m_known = false;
};

class BatteryGlyph : public CCNode {
public:
    static BatteryGlyph* create() {
        auto* node = new BatteryGlyph();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        delete node;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        setContentSize({48.f, 18.f});
        m_draw = PaimonDrawNode::create();
        if (m_draw) addChild(m_draw, 0);
        m_bolt = icon("paim_dock_bolt.png"_spr, nullptr, 11.f);
        if (m_bolt) {
            m_bolt->setPosition({9.f, 9.f});
            m_bolt->setVisible(false);
            addChild(m_bolt, 2);
        }
        m_label = CCLabelBMFont::create("--", "bigFont.fnt");
        if (m_label) {
            m_label->setAnchorPoint({0.f, 0.5f});
            m_label->setScale(0.28f);
            m_label->setPosition({22.f, 9.5f});
            addChild(m_label, 2);
        }
        return true;
    }

    void setState(bool hasBattery, int percent, bool charging) {
        setVisible(hasBattery);
        m_target = hasBattery ? clamp01(percent / 100.f) : 0.f;
        bool const plugged = charging && !m_charging;
        m_percent = percent;
        m_charging = charging;
        if (m_bolt) {
            m_bolt->setVisible(charging);
            if (plugged) pop(m_bolt, m_boltScale() * 0.2f, m_boltScale(), 0.45f);
        }
        if (m_label) {
            std::string text = percent < 0 ? "--" : std::to_string(percent) + "%";
            m_label->setString(text.c_str());
            m_label->setColor(charging ? ccColor3B{140, 255, 170}
                : percent >= 0 && percent <= 15 ? ccColor3B{255, 120, 110} : ccColor3B{255, 255, 255});
        }
    }

    void tick(float dt, float time) {
        m_shown += (m_target - m_shown) * std::min(1.f, dt * 6.f);
        if (m_bolt && m_charging && m_bolt->getActionByTag(77) == nullptr) {
            m_bolt->setScale(m_boltScale() * (1.f + 0.08f * std::sin(time * 4.f)));
        }
        bool const low = !m_charging && m_percent >= 0 && m_percent <= 15;
        float const blink = low ? 0.55f + 0.45f * std::abs(std::sin(time * 2.4f)) : 1.f;
        redraw(blink);
    }

private:
    float m_boltScale() const {
        if (!m_bolt) return 1.f;
        float const maxDim = std::max(m_bolt->getContentSize().width, m_bolt->getContentSize().height);
        return maxDim > 0.f ? 11.f / maxDim : 1.f;
    }

    void redraw(float alpha) {
        if (!m_draw) return;
        m_draw->clear();
        auto rect = [&](float x0, float y0, float x1, float y1, ccColor4F const& color) {
            CCPoint pts[4] = {ccp(x0, y0), ccp(x1, y0), ccp(x1, y1), ccp(x0, y1)};
            m_draw->drawPolygon(pts, 4, color, 0.f, color);
        };
        // black outline, white shell, dark well, colored level, nub
        rect(0.f, 3.5f, 18.f, 14.5f, {0.f, 0.f, 0.f, 0.95f});
        rect(18.f, 6.5f, 20.5f, 11.5f, {0.f, 0.f, 0.f, 0.95f});
        rect(1.f, 4.5f, 17.f, 13.5f, {1.f, 1.f, 1.f, 1.f});
        rect(18.f, 7.5f, 19.5f, 10.5f, {1.f, 1.f, 1.f, 1.f});
        rect(2.f, 5.5f, 16.f, 12.5f, {0.08f, 0.08f, 0.12f, 1.f});
        ccColor4F fill{0.43f, 0.86f, 1.f, alpha};
        if (m_charging) fill = {0.47f, 0.9f, 0.55f, alpha};
        else if (m_percent >= 0 && m_percent <= 15) fill = {1.f, 0.35f, 0.31f, alpha};
        else if (m_percent >= 0 && m_percent <= 35) fill = {1.f, 0.77f, 0.27f, alpha};
        float const width = std::max(1.f, 13.f * m_shown);
        rect(2.5f, 6.f, 2.5f + width, 12.f, fill);
        rect(2.5f, 10.4f, 2.5f + width, 12.f, {1.f, 1.f, 1.f, 0.28f * alpha});
    }

    PaimonDrawNode* m_draw = nullptr;
    CCSprite* m_bolt = nullptr;
    CCLabelBMFont* m_label = nullptr;
    float m_shown = 0.f;
    float m_target = 1.f;
    int m_percent = -1;
    bool m_charging = false;
};

// ---- dock ---------------------------------------------------------------------------------

class StatusDock : public CCLayer {
public:
    static StatusDock* create() {
        auto* node = new StatusDock();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        delete node;
        return nullptr;
    }

    bool init() override {
        if (!CCLayer::init()) return false;
        ignoreAnchorPointForPosition(false);
        setAnchorPoint({1.f, 1.f});
        setID("paimon-status-dock"_spr);
        setTouchEnabled(true);
        m_motion = paimon::ui::motionEnabled();
        buildPill();
        buildPanel();
        layoutPill();
        syncDevices(true);
        paintBadge(false);
        applyPose();
        scheduleUpdate();
        return true;
    }

    void onEnter() override {
        CCLayer::onEnter();
        m_inboxListener = QuickInbox::get().addChangedListener([this] { this->onInbox(); });
        for (auto* menu : {m_pillMenu, m_headerMenu, m_volumeMenu, m_tabsMenu, m_listMenu, m_inputMenu}) {
            if (menu) menu->setTouchPriority(-220);
        }
        startDevicePolling();
        relayout();
        syncDevices(true);
        maybeAutoRefresh(kIdleRefresh);
    }

    void onExit() override {
        stopDevicePolling();
        QuickInbox::get().removeChangedListener(m_inboxListener);
        m_inboxListener = 0;
        if (m_reply) m_reply->unfocus();
        CCLayer::onExit();
    }

    ~StatusDock() override {
        stopDevicePolling();
        QuickInbox::get().removeChangedListener(m_inboxListener);
        m_inboxListener = 0;
    }

    void startDevicePolling() {
#if defined(GEODE_IS_DESKTOP)
        if (m_pollThread.joinable()) return;
        m_pollStop.store(false, std::memory_order_release);
        m_pollThread = std::thread([this] { devicePollLoop(); });
#endif
    }

    void stopDevicePolling() {
#if defined(GEODE_IS_DESKTOP)
        m_pollStop.store(true, std::memory_order_release);
        if (m_pollThread.joinable()) m_pollThread.join();
#endif
    }

    void devicePollLoop() {
#if defined(GEODE_IS_DESKTOP)
        while (!m_pollStop.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            PowerInfo power = readPower();
            RadioInfo radio = readRadio();
            SystemVolume system = readSystemVolume();
            {
                std::lock_guard<std::mutex> lock(m_deviceMutex);
                m_cachedPower = power;
                m_cachedRadio = radio;
                m_cachedSystem = system;
            }
            for (int i = 0; i < 50 && !m_pollStop.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
#endif
    }

    void removeDeferred(float) {
        if (getParent()) removeFromParentAndCleanup(true);
    }

    void relayout() {
        auto* parent = getParent();
        if (!parent) return;
        CCSize const win = CCDirector::sharedDirector()->getWinSize();
        float right = win.width - 8.f;
        float const top = win.height - 6.f;
        if (auto* side = parent->getChildByID("right-side-menu")) {
            CCRect const sideBox = side->boundingBox();
            CCRect const pill(right - m_pillW, top - kPillH, m_pillW, kPillH);
            if (sideBox.intersectsRect(pill)) right = sideBox.getMinX() - 6.f;
        }
        float const hi = win.width - 8.f;
        float const lo = std::min(hi, 8.f + (kPanelW + 4.f) * 0.6f);
        right = std::clamp(right, lo, hi);
        float const fitW = std::max(140.f, right - 8.f);
        float const fitH = std::max(180.f, top - 6.f);
        float scale = std::min(1.f, fitW / (kPanelW + 4.f));
        scale = std::min(scale, fitH / (kPillH + kPanelH + 6.f));
        setScale(std::max(0.6f, scale));
        setContentSize({m_pillW, kPillH});
        setPosition({right, top});
    }

    void update(float dt) override {
        dt = std::min(dt, 0.05f);
        m_time += dt;
        m_writeGate = std::max(0.f, m_writeGate - dt);
        if (m_open) m_reveal += dt;
        stepSpring(dt);
        stepVolumes(dt);
        stepTabs(dt);
        stepRefresh(dt);
        applyPose();

        if (m_wifi) m_wifi->tick(m_time);
        if (m_battery) m_battery->tick(dt, m_time);
        if (m_launchGlow) {
            float const target = m_open ? 150.f : 0.f;
            m_glowAlpha += (target - m_glowAlpha) * std::min(1.f, dt * 9.f);
            m_launchGlow->setOpacity(static_cast<GLubyte>(m_glowAlpha * (0.85f + 0.15f * std::sin(m_time * 3.f))));
        }
        // idle nudge so pending messages are noticed without opening the dock
        if (m_unread > 0 && !m_open) {
            m_bellIdle += dt;
            if (m_bellIdle > 6.f) {
                m_bellIdle = 0.f;
                if (m_motion) wiggle(m_bell, 16.f);
            }
        }

        m_poll += dt;
        if (m_poll >= 5.f) {
            m_poll = 0.f;
            syncDevices(false);
            if (m_open) maybeAutoRefresh(kOpenRefresh);
        }
        // a scene-attached (ephemeral) dock must not float over running
        // gameplay once its panel is closed, however it was closed.
        if (!m_open && getParent() && typeinfo_cast<CCScene*>(getParent())) {
            auto* pl = PlayLayer::get();
            if (pl && !pl->m_isPaused) {
                m_ephemeralAge += dt;
                if (m_ephemeralAge > 0.4f) {
                    m_ephemeralAge = -1e9f;
                    scheduleOnce(schedule_selector(StatusDock::removeDeferred), 0.f);
                    return;
                }
            } else {
                m_ephemeralAge = 0.f;
            }
        } else {
            m_ephemeralAge = 0.f;
        }
        if (m_dirty) {
            m_dirty = false;
            rebuildList();
            refreshDetail();
        }
    }

    void registerWithTouchDispatcher() override {
        if (auto* dispatcher = CCDirector::sharedDirector()->getTouchDispatcher()) {
            dispatcher->addTargetedDelegate(this, -150, true);
        }
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        CCPoint const world = touch->getLocation();
        m_drag = hitSlider(world);
        if (m_drag >= 0) {
            m_rows[m_drag].pressed = true;
            applyDrag(world);
            return true;
        }
        bool const onPill = insideNode(this, world);
        bool const onPanel = m_panel && m_panel->isVisible() && insideNode(m_panel, world);
        if (m_open && m_shown > 0.45f && !onPill && !onPanel) {
            closePanel();
            return true;
        }
        return onPill || onPanel;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        if (m_drag >= 0) applyDrag(touch->getLocation());
    }

    void ccTouchEnded(CCTouch* touch, CCEvent*) override {
        if (m_drag >= 0) {
            applyDrag(touch->getLocation());
            if (m_drag == 2) writeSystemVolume(m_rows[2].target);
            m_rows[m_drag].pressed = false;
        }
        m_drag = -1;
    }

    void ccTouchCancelled(CCTouch*, CCEvent*) override {
        if (m_drag >= 0) m_rows[m_drag].pressed = false;
        m_drag = -1;
    }

    // external panel API (quick keybind in any layer)
    bool panelOpen() const { return m_open; }
    void openDockPanel() { if (!m_open) onToggle(nullptr); }
    void closeDockPanel() { if (m_open) closePanel(); }

    void onToggle(CCObject*) {
        if (m_open) {
            closePanel();
            return;
        }
        m_open = true;
        m_goal = 1.f;
        m_reveal = 0.f;
        m_motion = paimon::ui::motionEnabled();
        m_rowAnimDir = 0;
        m_rowAnim = true;
        m_dirty = true;
        setInteractive(true);
        if (m_launchIcon) pop(m_launchIcon, m_launchScale * 1.3f, m_launchScale);
        lastAutoRefresh() = nowSeconds();
        QuickInbox::get().refreshAll();
    }

    void onTab(CCObject* sender) {
        int const tab = sender ? std::clamp(static_cast<CCNode*>(sender)->getTag(), 0, 2) : 0;
        if (tab == m_tab) return;
        m_rowAnimDir = tab > m_tab ? 1 : -1;
        m_tab = tab;
        m_page = 0;
        m_rowAnim = true;
        m_selectedThread = 0;
        m_selectedNotif = 0;
        if (m_reply) m_reply->unfocus();
        if (m_tabIcons[tab]) pop(m_tabIcons[tab], m_tabIconScale[tab] * 1.35f, m_tabIconScale[tab]);
        paintTabs();
        m_dirty = true;
    }

    void onPage(CCObject* sender) {
        int const delta = sender ? static_cast<CCNode*>(sender)->getTag() : 1;
        int const pages = pageCount();
        int const next = std::clamp(m_page + delta, 0, std::max(0, pages - 1));
        if (next == m_page) return;
        m_rowAnimDir = delta > 0 ? 1 : -1;
        m_page = next;
        m_rowAnim = true;
        m_dirty = true;
    }

    void onPick(CCObject* sender) {
        int const slot = sender ? static_cast<CCNode*>(sender)->getTag() : -1;
        if (slot < 0 || slot >= static_cast<int>(m_rowIds.size())) return;
        int const id = m_rowIds[static_cast<size_t>(slot)];
        if (m_tab == 0) {
            m_selectedNotif = id;
            m_selectedThread = 0;
        } else {
            m_selectedThread = id;
            m_selectedNotif = 0;
            // emits synchronously; the list rebuild is deferred to update() so this item is not
            // removed from inside its own callback.
            QuickInbox::get().refreshThread(id);
        }
        paintSelection();
        m_detailAnim = true;
        m_dirty = true;
    }

    void onRefresh(CCObject*) {
        lastAutoRefresh() = nowSeconds();
        if (m_refreshIcon) pop(m_refreshIcon, m_refreshScale * 0.8f, m_refreshScale);
        QuickInbox::get().refreshAll();
        if (m_selectedThread > 0) QuickInbox::get().refreshThread(m_selectedThread);
    }

    void onMute(CCObject* sender) {
        int const index = sender ? std::clamp(static_cast<CCNode*>(sender)->getTag(), 0, 2) : 0;
        auto& row = m_rows[index];
        if (!row.enabled) return;
        float next;
        if (row.target > 0.005f) {
            restoreLevel(index) = row.target;
            next = 0.f;
        } else {
            float const saved = restoreLevel(index);
            next = saved > 0.005f ? saved : 0.6f;
        }
        setChannel(index, next, true);
        if (row.icon) pop(row.icon, row.iconScale * 0.6f, row.iconScale);
        if (row.pct) pop(row.pct, 0.42f, 0.3f);
    }

    void onSend(CCObject*) {
        if (m_tab == 0 || m_selectedThread <= 0 || !m_reply) return;
        auto& inbox = QuickInbox::get();
        if (inbox.sending()) return;
        std::string text = m_reply->getString();
        if (m_sendIcon && m_motion) {
            m_sendIcon->stopAllActions();
            m_sendIcon->setPosition(m_sendHome);
            m_sendIcon->setOpacity(255);
            m_sendIcon->runAction(CCSequence::create(
                CCSpawn::create(
                    CCEaseIn::create(CCMoveBy::create(0.18f, {14.f, 6.f}), 2.f),
                    CCFadeOut::create(0.18f),
                    nullptr
                ),
                CCPlace::create(m_sendHome - CCPoint{10.f, 0.f}),
                CCSpawn::create(
                    CCEaseOut::create(CCMoveTo::create(0.2f, m_sendHome), 2.f),
                    CCFadeIn::create(0.2f),
                    nullptr
                ),
                nullptr
            ));
        }
        inbox.send(m_selectedThread, std::move(text));
    }

    void onEnterReply(std::string const&) {
        onSend(nullptr);
    }

private:
    struct VolumeRow {
        CCMenuItemSpriteExtra* button = nullptr;
        CCSprite* icon = nullptr;
        CCLabelBMFont* name = nullptr;
        CCScale9Sprite* fill = nullptr;
        CCSprite* thumb = nullptr;
        CCSprite* glow = nullptr;
        CCLabelBMFont* pct = nullptr;
        char const* onFrame = nullptr;
        char const* offFrame = nullptr;
        ccColor3B color{255, 255, 255};
        float iconScale = 1.f;
        float thumbScale = 1.f;
        float left = 0.f;
        float width = 200.f;
        float y = 0.f;
        float target = 0.f;
        float shown = 0.f;
        float press = 0.f;
        int lastPct = -1;
        bool muted = false;
        bool enabled = true;
        bool pressed = false;
    };

    // ---- construction -----------------------------------------------------------------

    void buildPill() {
        m_pillFace = CCNode::create();
        m_pillFace->setContentSize({120.f, kPillH});

        m_pillBg = paimon::ui::makeInset({120.f, kPillH}, 165);
        if (m_pillBg) m_pillFace->addChild(m_pillBg, 0);
        m_pillRim = slice("GJ_square07.png", {120.f, kPillH}, 0.25f);
        if (m_pillRim) {
            m_pillRim->setAnchorPoint({0.f, 0.f});
            m_pillRim->setOpacity(120);
            m_pillFace->addChild(m_pillRim, 1);
        }

        m_wifi = WifiGlyph::create();
        if (m_wifi) m_pillFace->addChild(m_wifi, 3);
        m_battery = BatteryGlyph::create();
        if (m_battery) m_pillFace->addChild(m_battery, 3);
        m_pc = icon("paim_dock_pc.png"_spr, nullptr, 15.f);
        if (m_pc) m_pillFace->addChild(m_pc, 3);

        m_divider = CCLayerColor::create({255, 255, 255, 60}, 1.f, kPillH - 12.f);
        if (m_divider) m_pillFace->addChild(m_divider, 2);

        m_bell = CCNode::create();
        m_bell->setContentSize({18.f, 18.f});
        m_bell->setAnchorPoint({0.5f, 0.5f});
        if (auto* glyph = icon("paim_dock_bell.png"_spr, "accountBtn_requests_001.png", 15.f)) {
            glyph->setPosition({9.f, 9.f});
            m_bell->addChild(glyph);
        }
        m_pillFace->addChild(m_bell, 3);
        m_badge = icon("paim_dock_badge.png"_spr, "uiDot_001.png", 11.f);
        if (m_badge) {
            m_badgeScale = m_badge->getScale();
            m_badge->setPosition({16.f, 15.f});
            m_badge->setVisible(false);
            m_bell->addChild(m_badge, 2);
            m_badgeLabel = CCLabelBMFont::create("", "bigFont.fnt");
            if (m_badgeLabel) {
                CCSize const size = m_badge->getContentSize();
                m_badgeLabel->setPosition({size.width * 0.5f, size.height * 0.52f});
                m_badgeLabel->setScale(0.22f / std::max(0.01f, m_badgeScale));
                m_badge->addChild(m_badgeLabel);
            }
        }

        m_launchGlow = icon("paim_dock_glow.png"_spr, nullptr, 34.f);
        if (m_launchGlow) {
            m_launchGlow->setColor(kGold);
            m_launchGlow->setOpacity(0);
            m_launchGlow->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            m_pillFace->addChild(m_launchGlow, 2);
        }
        m_launchIcon = icon("paim_dock_launch.png"_spr, "GJ_optionsBtn_001.png", 17.f);
        if (m_launchIcon) {
            m_launchScale = m_launchIcon->getScale();
            m_pillFace->addChild(m_launchIcon, 3);
        }

        m_pillMenu = CCMenu::create();
        m_pillMenu->setPosition({0.f, 0.f});
        m_pillMenu->setTouchPriority(-220);
        addChild(m_pillMenu, 3);
        m_pillItem = CCMenuItemSpriteExtra::create(m_pillFace, this, menu_selector(StatusDock::onToggle));
        if (m_pillItem) {
            m_pillItem->setID("paimon-status-launch"_spr);
            m_pillItem->m_scaleMultiplier = 1.06f;
            m_pillMenu->addChild(m_pillItem);
        }
    }

    CCNode* addSection(int index) {
        auto* node = CCNode::create();
        node->setContentSize({kPanelW, kPanelH});
        node->setAnchorPoint({0.f, 0.f});
        m_clip->addChild(node, 2 + index);
        m_sections[index] = node;
        return node;
    }

    void buildPanel() {
        m_panel = CCNode::create();
        m_panel->setContentSize({kPanelW, kPanelH});
        m_panel->setAnchorPoint({1.f, 1.f});
        m_panel->setID("paimon-status-dock-panel"_spr);
        addChild(m_panel, 1);

        // drop shadow and the reveal edge live outside the clip
        m_shadow = icon("paim_dock_glow.png"_spr, nullptr, 64.f);
        if (m_shadow) {
            m_shadow->setColor({0, 0, 0});
            m_shadow->setAnchorPoint({0.5f, 1.f});
            m_panel->addChild(m_shadow, -1);
        }

        m_stencil = PaimonDrawNode::create();
        if (m_stencil) {
            CCPoint rect[4] = {ccp(-6.f, -kPanelH - 6.f), ccp(kPanelW + 6.f, -kPanelH - 6.f),
                ccp(kPanelW + 6.f, 6.f), ccp(-6.f, 6.f)};
            ccColor4F const white{1.f, 1.f, 1.f, 1.f};
            m_stencil->drawPolygon(rect, 4, white, 0.f, white);
            m_stencil->setPosition({0.f, kPanelH});
        }
        m_clip = CCClippingNode::create(m_stencil);
        m_clip->setContentSize({kPanelW, kPanelH});
        m_panel->addChild(m_clip, 0);

        if (auto* bg = paimon::SpriteHelper::safeCreateScale9("GJ_square01.png")) {
            bg->setAnchorPoint({0.f, 0.f});
            bg->setContentSize({kPanelW, kPanelH});
            m_clip->addChild(bg, 0);
        }

        m_edge = icon("paim_dock_glow.png"_spr, nullptr, 64.f);
        if (m_edge) {
            m_edge->setColor(kGold);
            m_edge->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            m_edge->setScaleX(kPanelW * 1.1f / 64.f);
            m_edge->setScaleY(0.28f);
            m_edge->setOpacity(0);
            m_panel->addChild(m_edge, 4);
        }

        buildHeader(addSection(0));
        buildVolumes(addSection(1));
        buildTabs(addSection(2));
        buildList(addSection(3));
        buildDetail(addSection(4));
        buildInput(addSection(5));

        setInteractive(false);
        paintTabs();
    }

    void buildHeader(CCNode* section) {
        if (auto* glyph = icon("paim_dock_launch.png"_spr, "GJ_optionsBtn_001.png", 15.f)) {
            glyph->setPosition({kPad + 9.f, kHeaderY});
            section->addChild(glyph, 2);
            m_headerIcon = glyph;
        }
        if (auto* title = CCLabelBMFont::create(tx("Centro de control", "Control Center"), "goldFont.fnt")) {
            title->setAnchorPoint({0.f, 0.5f});
            title->setPosition({kPad + 22.f, kHeaderY + 1.f});
            title->setScale(0.55f);
            paimon::ui::shrinkLabelToFit(title, kInnerW - 70.f);
            section->addChild(title, 2);
        }
        m_headerMenu = makeMenu(section, 3);
        auto* plate = CCNode::create();
        plate->setContentSize({22.f, 22.f});
        m_refreshIcon = icon("GJ_updateBtn_001.png", "GJ_replayBtn_001.png", 20.f);
        if (m_refreshIcon) {
            m_refreshScale = m_refreshIcon->getScale();
            m_refreshIcon->setPosition({11.f, 11.f});
            plate->addChild(m_refreshIcon);
        }
        m_refresh = CCMenuItemSpriteExtra::create(plate, this, menu_selector(StatusDock::onRefresh));
        if (m_refresh) {
            m_refresh->setPosition({kPanelW - kPad - 11.f, kHeaderY});
            m_headerMenu->addChild(m_refresh);
        }
        if (auto* rule = paimon::ui::makeDivider(kInnerW, kGold, 110)) {
            rule->setPosition({kPanelW * 0.5f, kHeaderY - 13.f});
            section->addChild(rule, 1);
        }
    }

    void buildVolumes(CCNode* section) {
        if (auto* card = paimon::ui::makeInset({kInnerW, kVolH}, 80)) {
            card->setPosition({kPad, kVolTop - kVolH});
            section->addChild(card, 0);
        }
        m_volumeMenu = makeMenu(section, 6);

        struct Spec {
            char const* es;
            char const* en;
            char const* on;
            char const* off;
            ccColor3B color;
        };
        Spec const specs[3] = {
            {"Efectos", "Sound effects", "GJ_audioOnBtn_001.png", "GJ_audioOffBtn_001.png", {255, 176, 70}},
            {"Musica", "Music", "GJ_musicOnBtn_001.png", "GJ_musicOffBtn_001.png", {120, 220, 255}},
            {"Sistema", "System", "paim_dock_speaker.png"_spr, "paim_dock_speakerOff.png"_spr, {150, 240, 140}},
        };

        for (int i = 0; i < 3; ++i) {
            auto const& spec = specs[i];
            auto& row = m_rows[i];
            row.onFrame = spec.on;
            row.offFrame = spec.off;
            row.color = spec.color;
            float const cy = kVolTop - 3.f - kVolRowH * (static_cast<float>(i) + 0.5f);
            row.y = cy - 5.f;
            row.left = kPad + 34.f;
            row.width = kInnerW - 34.f - 12.f;

            row.icon = icon(spec.on, "GJ_infoIcon_001.png", 19.f);
            if (row.icon) {
                row.iconScale = row.icon->getScale();
                auto* holder = CCNode::create();
                holder->setContentSize({22.f, 22.f});
                row.icon->setPosition({11.f, 11.f});
                holder->addChild(row.icon);
                row.button = CCMenuItemSpriteExtra::create(holder, this, menu_selector(StatusDock::onMute));
                if (row.button) {
                    row.button->setTag(i);
                    row.button->setPosition({kPad + 16.f, cy});
                    m_volumeMenu->addChild(row.button);
                }
            }

            row.name = CCLabelBMFont::create(tx(spec.es, spec.en), "chatFont.fnt");
            if (row.name) {
                row.name->setAnchorPoint({0.f, 0.5f});
                row.name->setScale(0.45f);
                row.name->setPosition({row.left, cy + 6.f});
                section->addChild(row.name, 3);
            }
            row.pct = CCLabelBMFont::create("0%", "bigFont.fnt");
            if (row.pct) {
                row.pct->setAnchorPoint({1.f, 0.5f});
                row.pct->setScale(0.3f);
                row.pct->setPosition({row.left + row.width + 2.f, cy + 6.f});
                section->addChild(row.pct, 3);
            }

            if (auto* groove = paimon::SpriteHelper::safeCreateScale9("slidergroove_02.png")) {
                groove->setAnchorPoint({0.f, 0.5f});
                groove->setContentSize({row.width, 9.f});
                groove->setPosition({row.left, row.y});
                section->addChild(groove, 3);
            }
            row.fill = paimon::SpriteHelper::safeCreateScale9("sliderBar.png");
            if (row.fill) {
                row.fill->setAnchorPoint({0.f, 0.5f});
                row.fill->setColor(spec.color);
                row.fill->setPosition({row.left + 2.f, row.y});
                row.fill->setContentSize({4.f, 5.f});
                section->addChild(row.fill, 4);
            }
            row.glow = icon("paim_dock_glow.png"_spr, nullptr, 30.f);
            if (row.glow) {
                row.glow->setColor(spec.color);
                row.glow->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
                row.glow->setOpacity(0);
                row.glow->setPosition({row.left, row.y});
                section->addChild(row.glow, 5);
            }
            row.thumb = paimon::SpriteHelper::safeCreate("sliderthumb.png");
            if (row.thumb) {
                fitIcon(row.thumb, 14.f);
                row.thumbScale = row.thumb->getScale();
                row.thumb->setPosition({row.left, row.y});
                section->addChild(row.thumb, 6);
            }
        }
    }

    void buildTabs(CCNode* section) {
        if (auto* bar = paimon::ui::makeInset({kTabsW, kTabsH}, 90)) {
            bar->setPosition({kPad, kTabsY - kTabsH * 0.5f});
            section->addChild(bar, 0);
        }
        m_tabGlow = slice("GJ_button_02.png", {kTabW - 4.f, kTabsH - 4.f}, 0.3f);
        if (m_tabGlow) {
            m_tabGlow->setAnchorPoint({0.5f, 0.5f});
            m_tabX = tabCenter(0);
            m_tabGlow->setPosition({m_tabX, kTabsY});
            section->addChild(m_tabGlow, 1);
        }

        m_tabsMenu = makeMenu(section, 3);
        char const* icons[] = {"paim_dock_bell.png"_spr, "accountBtn_friends_001.png", "accountBtn_messages_001.png"};
        for (int i = 0; i < 3; ++i) {
            auto* face = CCNode::create();
            face->setContentSize({kTabW, kTabsH});
            if (auto* glyph = icon(icons[i], "GJ_infoIcon_001.png", 13.f)) {
                glyph->setPosition({13.f, kTabsH * 0.5f});
                face->addChild(glyph, 2);
                m_tabIcons[i] = glyph;
                m_tabIconScale[i] = glyph->getScale();
            }
            if (auto* label = CCLabelBMFont::create("", "chatFont.fnt")) {
                label->setAnchorPoint({0.f, 0.5f});
                label->setPosition({23.f, kTabsH * 0.5f});
                face->addChild(label, 2);
                m_tabLabels[i] = label;
            }
            if (auto* badge = icon("paim_dock_badge.png"_spr, "uiDot_001.png", 9.f)) {
                badge->setPosition({19.f, kTabsH - 6.f});
                badge->setVisible(false);
                face->addChild(badge, 3);
                m_tabBadges[i] = badge;
                m_tabBadgeScale = badge->getScale();
                if (auto* count = CCLabelBMFont::create("", "bigFont.fnt")) {
                    CCSize const size = badge->getContentSize();
                    count->setPosition({size.width * 0.5f, size.height * 0.52f});
                    count->setScale(0.18f / std::max(0.01f, m_tabBadgeScale));
                    badge->addChild(count);
                    m_tabBadgeLabels[i] = count;
                }
            }
            auto* item = CCMenuItemSpriteExtra::create(face, this, menu_selector(StatusDock::onTab));
            if (!item) continue;
            item->setTag(i);
            item->m_scaleMultiplier = 1.05f;
            item->setPosition({tabCenter(i), kTabsY});
            m_tabs[i] = item;
            m_tabsMenu->addChild(item);
        }

        float const pagerL = kPad + kTabsW + 4.f;
        float const pagerR = kPad + kInnerW;
        float const pagerC = (pagerL + pagerR) * 0.5f;
        for (int dir : {-1, 1}) {
            auto* arrow = icon("GJ_arrow_03_001.png", "GJ_arrow_01_001.png", 13.f);
            if (!arrow) continue;
            if (dir > 0) arrow->setFlipX(true);
            auto* holder = CCNode::create();
            holder->setContentSize({16.f, 20.f});
            arrow->setPosition({8.f, 10.f});
            holder->addChild(arrow);
            auto* item = CCMenuItemSpriteExtra::create(holder, this, menu_selector(StatusDock::onPage));
            if (!item) continue;
            item->setTag(dir);
            item->setPosition({dir < 0 ? pagerL + 8.f : pagerR - 8.f, kTabsY});
            m_tabsMenu->addChild(item);
            (dir < 0 ? m_prevPage : m_nextPage) = item;
        }
        m_pageLabel = CCLabelBMFont::create("1/1", "bigFont.fnt");
        if (m_pageLabel) {
            m_pageLabel->setScale(0.26f);
            m_pageLabel->setPosition({pagerC, kTabsY});
            section->addChild(m_pageLabel, 3);
        }
    }

    void buildList(CCNode* section) {
        if (auto* well = CCLayerColor::create(kListColor, kInnerW, kListH)) {
            well->setPosition({kPad, kListBottom});
            section->addChild(well, 0);
        }
        for (int i = 0; i < kRowsPerPage; ++i) {
            auto const color = i % 2 == 0 ? kRowDark : kRowLight;
            if (auto* stripe = CCLayerColor::create(color, kInnerW - 6.f, kRowH - (i == 0 || i == kRowsPerPage - 1 ? 3.f : 0.f))) {
                float const y = kListTop - kRowH * static_cast<float>(i + 1) + (i == kRowsPerPage - 1 ? 3.f : 0.f);
                stripe->setPosition({kPad + 3.f, y});
                section->addChild(stripe, 1);
            }
            if (i > 0) {
                if (auto* line = CCLayerColor::create({0, 0, 0, 55}, kInnerW - 6.f, 1.f)) {
                    line->setPosition({kPad + 3.f, kListTop - kRowH * static_cast<float>(i)});
                    section->addChild(line, 2);
                }
            }
        }
        if (auto* frame = slice("GJ_square07.png", {kInnerW, kListH}, 0.35f)) {
            frame->setAnchorPoint({0.f, 0.f});
            frame->setPosition({kPad, kListBottom});
            section->addChild(frame, 8);
        }
        m_listMenu = makeMenu(section, 4);

        m_empty = CCLabelBMFont::create("", "bigFont.fnt");
        if (m_empty) {
            m_empty->setScale(0.36f);
            m_empty->setPosition({kPanelW * 0.5f, kListBottom + kListH * 0.5f - 2.f});
            m_empty->setColor(kZeroColor);
            section->addChild(m_empty, 9);
        }
        m_spinner = geode::LoadingSpinner::create(22.f);
        if (m_spinner) {
            m_spinner->setPosition({kPanelW * 0.5f, kListBottom + kListH * 0.5f + 12.f});
            m_spinner->setVisible(false);
            section->addChild(m_spinner, 9);
        }
    }

    void buildDetail(CCNode* section) {
        if (auto* well = paimon::ui::makeInset({kInnerW, kDetailH}, 85)) {
            well->setPosition({kPad, kDetailTop - kDetailH});
            section->addChild(well, 0);
        }
        m_detail = CCNodeRGBA::create();
        if (!m_detail) return;
        m_detail->setCascadeOpacityEnabled(true);
        m_detail->setContentSize({kPanelW, kPanelH});
        m_detail->setAnchorPoint({0.f, 0.f});
        section->addChild(m_detail, 2);
    }

    void buildInput(CCNode* section) {
        float const inputW = kInnerW - 32.f;
        m_reply = TextInput::create(CCSize{inputW, 22.f}, tx("Responder...", "Reply..."), "chatFont.fnt");
        if (m_reply) {
            m_reply->setPosition({kPad + inputW * 0.5f, kInputY});
            m_reply->setCommonFilter(geode::CommonFilter::TextEmojis);
            m_reply->setMaxCharCount(180);
            m_reply->setEnabled(false);
            m_reply->setEnterCallback(paimon::ui::safeTextInputCallback<StatusDock>(
                WeakRef<StatusDock>(this), &StatusDock::onEnterReply));
            section->addChild(m_reply, 2);
        }
        m_inputMenu = makeMenu(section, 3);
        auto* plate = slice("GJ_button_01.png", {26.f, 22.f}, 0.3f);
        if (!plate) return;
        m_sendPlate = plate;
        m_sendIcon = icon("paim_dock_send.png"_spr, "GJ_arrow_01_001.png", 14.f);
        if (m_sendIcon) {
            m_sendHome = CCPoint{13.f, 11.f};
            m_sendIcon->setPosition(m_sendHome);
            plate->addChild(m_sendIcon, 2);
        }
        m_send = CCMenuItemSpriteExtra::create(plate, this, menu_selector(StatusDock::onSend));
        if (m_send) {
            m_send->setPosition({kPad + kInnerW - 13.f, kInputY});
            m_inputMenu->addChild(m_send);
        }
    }

    float tabCenter(int index) const {
        return kPad + kTabW * (static_cast<float>(index) + 0.5f);
    }

    void layoutPill() {
        float x = 7.f;
        float const cy = kPillH * 0.5f;
        auto place = [&](CCNode* node, float width) {
            if (!node || !node->isVisible()) return;
            node->setAnchorPoint({0.5f, 0.5f});
            node->setPosition({x + width * 0.5f, cy});
            x += width + 5.f;
        };
        place(m_wifi, 20.f);
        place(m_battery, 46.f);
        place(m_pc, 16.f);
        if (m_divider) {
            m_divider->setPosition({x - 1.f, 6.f});
            x += 4.f;
        }
        place(m_bell, 18.f);
        if (m_launchIcon) m_launchIcon->setPosition({x + 9.f, cy});
        if (m_launchGlow) m_launchGlow->setPosition({x + 9.f, cy});
        x += 18.f + 8.f;
        m_pillW = std::max(48.f, x);
        CCSize const size{m_pillW, kPillH};
        if (m_pillFace) m_pillFace->setContentSize(size);
        if (m_pillBg) m_pillBg->setContentSize(size);
        if (m_pillRim) m_pillRim->setContentSize(size);
        if (m_pillItem) {
            m_pillItem->setContentSize(size);
            if (auto* image = m_pillItem->getNormalImage()) {
                CCPoint const anchor = image->getAnchorPoint();
                image->setPosition(ccp(m_pillW * anchor.x, kPillH * anchor.y));
            }
            m_pillItem->setPosition({m_pillW * 0.5f, kPillH * 0.5f});
        }
        setContentSize(size);
    }

    // ---- animation --------------------------------------------------------------------

    void stepSpring(float dt) {
        if (!m_motion) {
            m_shown = m_goal;
            m_vel = 0.f;
            return;
        }
        bool const opening = m_goal > 0.5f;
        float const k = opening ? 230.f : 420.f;
        float const c = opening ? 21.f : 41.f;
        float const h = dt * 0.5f;
        for (int i = 0; i < 2; ++i) {
            float const force = (m_goal - m_shown) * k - m_vel * c;
            m_vel += force * h;
            m_shown += m_vel * h;
        }
        if (std::abs(m_goal - m_shown) < 0.002f && std::abs(m_vel) < 0.02f) {
            m_shown = m_goal;
            m_vel = 0.f;
        }
        m_shown = std::clamp(m_shown, -0.02f, 1.06f);
    }

    void applyPose() {
        if (!m_panel) return;
        float const shown = clamp01(m_shown);
        m_panel->setVisible(shown > 0.01f);
        m_panel->setPosition({m_pillW, -3.f});
        float const scale = 0.9f + 0.1f * std::min(m_shown, 1.04f);
        m_panel->setScale(std::max(0.f, scale));
        if (m_stencil) m_stencil->setScaleY(std::max(0.001f, shown));

        if (m_edge) {
            bool const moving = shown > 0.02f && shown < 0.985f;
            m_edge->setVisible(moving);
            m_edge->setPosition({kPanelW * 0.5f, kPanelH * (1.f - shown)});
            m_edge->setOpacity(static_cast<GLubyte>(230.f * std::sin(shown * 3.14159f)));
        }
        if (m_shadow) {
            m_shadow->setPosition({kPanelW * 0.5f + 3.f, kPanelH + 8.f});
            m_shadow->setScaleX((kPanelW + 34.f) / 64.f);
            m_shadow->setScaleY(std::max(0.001f, (kPanelH + 30.f) * shown / 64.f));
            m_shadow->setOpacity(static_cast<GLubyte>(120.f * shown));
        }

        // sections slide in from the right one after another while opening
        for (int i = 0; i < 6; ++i) {
            if (!m_sections[i]) continue;
            float dx = 0.f;
            if (m_open && m_motion) {
                float const p = (m_reveal - 0.045f * static_cast<float>(i)) / 0.3f;
                dx = (1.f - easeOutBack(p)) * 22.f;
            }
            m_sections[i]->setPositionX(dx);
        }

        if (m_headerIcon && m_open && m_motion) m_headerIcon->setRotation(std::sin(m_time * 1.6f) * 6.f);
        if (m_pillBg) {
            float const t = shown;
            m_pillBg->setColor({static_cast<GLubyte>(40.f * t), static_cast<GLubyte>(28.f * t), 0});
        }
    }

    void stepVolumes(float dt) {
        for (int i = 0; i < 3; ++i) {
            auto& row = m_rows[i];
            float const speed = row.pressed ? 30.f : 11.f;
            row.shown += (row.target - row.shown) * std::min(1.f, dt * (m_motion ? speed : 1000.f));
            float const pressGoal = row.pressed ? 1.f : 0.f;
            row.press += (pressGoal - row.press) * std::min(1.f, dt * 14.f);
            paintVolume(i);
        }
    }

    void stepTabs(float dt) {
        if (!m_tabGlow) return;
        float const goal = tabCenter(m_tab);
        float const prev = m_tabX;
        m_tabX += (goal - m_tabX) * std::min(1.f, dt * (m_motion ? 15.f : 1000.f));
        float const speed = std::abs(m_tabX - prev) / std::max(dt, 0.001f);
        float const stretch = 1.f + std::min(0.35f, speed / 900.f);
        m_tabGlow->setPositionX(m_tabX);
        m_tabGlow->setScaleX(stretch);
        m_tabGlow->setScaleY(1.f / std::sqrt(stretch));
    }

    void stepRefresh(float dt) {
        if (!m_refreshIcon) return;
        auto& inbox = QuickInbox::get();
        bool const busy = inbox.loadingList() || inbox.loadingThread() || inbox.sending();
        float rotation = m_refreshIcon->getRotation();
        if (busy) {
            rotation += dt * 420.f;
        } else {
            float const rest = std::ceil(rotation / 360.f) * 360.f;
            rotation += (rest - rotation) * std::min(1.f, dt * 10.f);
            if (std::abs(rest - rotation) < 0.5f) rotation = 0.f;
        }
        m_refreshIcon->setRotation(std::fmod(rotation, 720.f));
        if (m_spinner) {
            bool const show = inbox.loadingList() && m_rowIds.empty();
            m_spinner->setVisible(show && m_shown > 0.3f);
        }
    }

    void closePanel() {
        m_open = false;
        m_goal = 0.f;
        m_motion = paimon::ui::motionEnabled();
        setInteractive(false);
        if (m_reply) m_reply->unfocus();
        if (m_launchIcon) pop(m_launchIcon, m_launchScale * 0.8f, m_launchScale);
    }

    void setInteractive(bool on) {
        for (auto* menu : {m_headerMenu, m_volumeMenu, m_tabsMenu, m_listMenu, m_inputMenu}) {
            if (menu) menu->setTouchEnabled(on);
        }
        paintReply(on);
    }

    void paintReply(bool on) {
        bool const canReply = on && m_tab != 0 && m_selectedThread > 0;
        bool const sending = QuickInbox::get().sending();
        if (m_reply) {
            m_reply->setEnabled(canReply);
            if (!canReply) m_reply->unfocus();
            std::string const hint = m_tab == 0
                ? tx("Los avisos no tienen respuesta", "Alerts cannot be answered")
                : m_selectedThread > 0 ? tx("Responder...", "Reply...") : tx("Elige un chat para responder", "Pick a chat to reply");
            if (hint != m_replyHint) {
                m_replyHint = hint;
                m_reply->setPlaceholder(hint);
            }
        }
        if (m_send) m_send->setEnabled(canReply && !sending);
        GLubyte const alpha = canReply && !sending ? 255 : 110;
        if (m_sendPlate) m_sendPlate->setOpacity(alpha);
        if (m_sendIcon && !m_sendIcon->numberOfRunningActions()) m_sendIcon->setOpacity(alpha);
    }

    void maybeAutoRefresh(double interval) {
        auto& inbox = QuickInbox::get();
        if (!inbox.loggedIn() || inbox.loadingList()) return;
        double const now = nowSeconds();
        if (now - lastAutoRefresh() < interval) return;
        lastAutoRefresh() = now;
        inbox.refreshAll();
    }

    // ---- device + volume ----------------------------------------------------------------

    void syncDevices(bool forceLayout) {
#if defined(GEODE_IS_DESKTOP)
        PowerInfo power;
        RadioInfo radio;
        SystemVolume system;
        {
            std::lock_guard<std::mutex> lock(m_deviceMutex);
            power = m_cachedPower;
            radio = m_cachedRadio;
            if (m_drag < 0) system = m_cachedSystem;
        }
#else
        PowerInfo const power = readPower();
        RadioInfo const radio = readRadio();
        SystemVolume const system = m_drag < 0 ? readSystemVolume() : SystemVolume{};
#endif
        bool const desktopChanged = m_pc && m_pc->isVisible() != power.desktop;
        bool const batteryChanged = m_battery && m_battery->isVisible() != power.hasBattery;
        bool const bellChanged = m_bell && m_bell->isVisible() != QuickInbox::get().loggedIn();
        if (m_pc) m_pc->setVisible(power.desktop);
        if (m_bell) m_bell->setVisible(QuickInbox::get().loggedIn());
        if (m_rows[2].name && m_drag < 0) {
            char const* label = system.appOnly ? tx("Juego (Wine)", "Game (Wine)")
                : power.desktop ? tx("Sistema (PC)", "System (PC)") : tx("Sistema", "System");
            m_rows[2].name->setString(label);
        }
        if (m_battery) m_battery->setState(power.hasBattery, power.percent, power.charging);
        if (m_wifi) m_wifi->setBars(radio.bars, radio.known);
        if (forceLayout || desktopChanged || batteryChanged || bellChanged) {
            layoutPill();
            relayout();
        }
        if (m_drag < 0) {
            setChannel(0, sfxLevel(), false);
            setChannel(1, musicLevel(), false);
            m_rows[2].enabled = system.available;
            setChannel(2, system.available ? system.level : 0.f, false);
        }
    }

    // write = push to the engine/OS; otherwise only mirror an external change.
    void setChannel(int index, float value, bool write) {
        value = clamp01(value);
        auto& row = m_rows[index];
        row.target = value;
        if (write) {
            if (index == 0) writeSfx(value);
            else if (index == 1) writeMusic(value);
            else writeSystemVolume(value);
        }
        bool const muted = value <= 0.005f;
        if (muted != row.muted) {
            row.muted = muted;
            if (row.icon) {
                if (!swapFrame(row.icon, muted ? row.offFrame : row.onFrame)) {
                    row.icon->setColor(muted ? ccColor3B{150, 150, 150} : ccColor3B{255, 255, 255});
                }
                fitIcon(row.icon, 19.f);
                row.iconScale = row.icon->getScale();
            }
        }
    }

    void paintVolume(int index) {
        auto& row = m_rows[index];
        float const value = clamp01(row.shown);
        GLubyte const alpha = row.enabled ? 255 : 90;
        if (row.fill) {
            float const width = std::max(4.f, (row.width - 4.f) * value);
            row.fill->setVisible(value > 0.01f && row.enabled);
            row.fill->setContentSize({width, 5.f});
        }
        float const x = row.left + row.width * value;
        if (row.thumb) {
            row.thumb->setPosition({x, row.y});
            row.thumb->setScale(row.thumbScale * (1.f + 0.3f * row.press));
            row.thumb->setOpacity(alpha);
        }
        if (row.glow) {
            row.glow->setPosition({x, row.y});
            row.glow->setOpacity(static_cast<GLubyte>(row.enabled ? 40.f + 170.f * row.press : 0.f));
        }
        if (row.name) row.name->setOpacity(row.enabled ? 255 : 120);
        if (row.icon) row.icon->setOpacity(alpha);
        if (row.pct) {
            int const pct = static_cast<int>(std::lround(row.target * 100.f));
            int const key = row.enabled ? pct : -2;
            if (key != row.lastPct) {
                row.lastPct = key;
                std::string text = row.enabled ? std::to_string(pct) + "%" : std::string("--");
                row.pct->setString(text.c_str());
            }
            row.pct->setOpacity(row.enabled ? 255 : 120);
            row.pct->setColor(row.muted && row.enabled ? ccColor3B{255, 130, 120} : ccColor3B{255, 255, 255});
        }
    }

    int hitSlider(CCPoint const& world) const {
        if (!m_open || !m_panel || !m_panel->isVisible() || m_shown < 0.75f || !m_sections[1]) return -1;
        CCPoint const local = m_sections[1]->convertToNodeSpace(world);
        for (int i = 0; i < 3; ++i) {
            auto const& row = m_rows[i];
            if (!row.enabled) continue;
            if (local.x >= row.left - 8.f && local.x <= row.left + row.width + 8.f
                && std::abs(local.y - row.y) <= 9.f) {
                return i;
            }
        }
        return -1;
    }

    void applyDrag(CCPoint const& world) {
        if (m_drag < 0 || m_drag > 2 || !m_sections[1]) return;
        auto const& row = m_rows[m_drag];
        CCPoint const local = m_sections[1]->convertToNodeSpace(world);
        float const value = clamp01((local.x - row.left) / std::max(1.f, row.width));
        if (m_drag == 2) {
            setChannel(2, value, false);
            if (m_writeGate <= 0.f) {
                writeSystemVolume(value);
                m_writeGate = 0.07f;
            }
        } else {
            setChannel(m_drag, value, true);
        }
    }

    // ---- inbox --------------------------------------------------------------------------

    std::vector<ThreadItem const*> tabThreads() const {
        std::vector<ThreadItem const*> rows;
        for (auto const& thread : QuickInbox::get().threads()) {
            if (m_tab == 1 && thread.dm) continue;
            if (m_tab == 2 && !thread.dm) continue;
            rows.push_back(&thread);
        }
        return rows;
    }

    int itemCount() const {
        return m_tab == 0 ? static_cast<int>(QuickInbox::get().notifications().size())
                          : static_cast<int>(tabThreads().size());
    }

    int pageCount() const {
        return std::max(1, (itemCount() + kRowsPerPage - 1) / kRowsPerPage);
    }

    void onInbox() {
        paintBadge(true);
        paintTabs();
        m_dirty = true;
    }

    void paintBadge(bool animate) {
        int const count = QuickInbox::get().unreadCount();
        bool const grew = count > m_unread;
        m_unread = count;
        if (!m_badge) return;
        m_badge->setVisible(count > 0);
        if (count <= 0) return;
        if (m_badgeLabel) {
            std::string text = count > 99 ? "99+" : std::to_string(count);
            m_badgeLabel->setString(text.c_str());
            m_badgeLabel->limitLabelWidth(m_badge->getContentSize().width * 0.8f,
                0.22f / std::max(0.01f, m_badgeScale), 0.05f);
        }
        if (animate && grew && m_motion) {
            pop(m_badge, m_badgeScale * 1.8f, m_badgeScale, 0.5f);
            wiggle(m_bell, 22.f);
            m_bellIdle = 0.f;
        }
    }

    void paintTabs() {
        char const* names[] = {tx("Avisos", "Alerts"), tx("Grupos", "Groups"), "DMs"};
        int counts[3] = {0, 0, 0};
        for (auto const& note : QuickInbox::get().notifications()) if (note.fresh) ++counts[0];
        for (auto const& thread : QuickInbox::get().threads()) {
            if (thread.unread <= 0) continue;
            counts[thread.dm ? 2 : 1] += thread.unread;
        }
        for (int i = 0; i < 3; ++i) {
            bool const active = i == m_tab;
            if (m_tabLabels[i]) {
                m_tabLabels[i]->setString(names[i]);
                m_tabLabels[i]->setScale(0.46f);
                paimon::ui::shrinkLabelToFit(m_tabLabels[i], kTabW - 27.f);
                m_tabLabels[i]->setColor(active ? ccColor3B{255, 255, 255} : ccColor3B{200, 200, 210});
            }
            if (m_tabIcons[i]) m_tabIcons[i]->setOpacity(active ? 255 : 170);
            if (m_tabBadges[i]) {
                bool const show = counts[i] > 0;
                bool const appeared = show && (!m_tabBadges[i]->isVisible() || counts[i] > m_tabCounts[i]);
                m_tabBadges[i]->setVisible(show);
                if (m_tabBadgeLabels[i] && show) {
                    std::string text = counts[i] > 9 ? "9+" : std::to_string(counts[i]);
                    m_tabBadgeLabels[i]->setString(text.c_str());
                    m_tabBadgeLabels[i]->limitLabelWidth(m_tabBadges[i]->getContentSize().width * 0.8f,
                        0.18f / std::max(0.01f, m_tabBadgeScale), 0.05f);
                }
                if (appeared && m_motion) pop(m_tabBadges[i], m_tabBadgeScale * 1.7f, m_tabBadgeScale, 0.45f);
            }
            m_tabCounts[i] = counts[i];
        }
    }

    struct RowData {
        int id = 0;
        std::string title;
        std::string sub;
        std::string age;
        char const* icon = nullptr;
        char const* fallback = nullptr;
        int unread = 0;
        bool fresh = false;
    };

    std::vector<RowData> pageRows() const {
        std::vector<RowData> all;
        auto& inbox = QuickInbox::get();
        if (m_tab == 0) {
            for (auto const& note : inbox.notifications()) {
                RowData row;
                row.id = note.id;
                row.title = note.title;
                row.sub = note.username.empty() ? note.body : note.username;
                row.age = note.age;
                row.icon = "paim_dock_bell.png"_spr;
                row.fallback = "GJ_infoIcon_001.png";
                row.fresh = note.fresh;
                all.push_back(std::move(row));
            }
        } else {
            for (auto const* thread : tabThreads()) {
                RowData row;
                row.id = thread->id;
                row.title = thread->title;
                if (!thread->lastSender.empty()) row.sub = thread->lastSender;
                if (!thread->dm && thread->members > 0) {
                    std::string members = std::to_string(thread->members) + tx(" miembros", " members");
                    row.sub = row.sub.empty() ? members : row.sub + "  -  " + members;
                }
                row.age = thread->age;
                row.icon = thread->dm ? "accountBtn_messages_001.png" : "accountBtn_friends_001.png";
                row.fallback = "GJ_infoIcon_001.png";
                row.unread = thread->unread;
                all.push_back(std::move(row));
            }
        }
        size_t const begin = static_cast<size_t>(m_page) * kRowsPerPage;
        if (begin >= all.size()) return {};
        size_t const end = std::min(all.size(), begin + kRowsPerPage);
        return std::vector<RowData>(all.begin() + static_cast<std::ptrdiff_t>(begin),
                                    all.begin() + static_cast<std::ptrdiff_t>(end));
    }

    void rebuildList() {
        if (!m_listMenu) return;
        m_page = std::clamp(m_page, 0, pageCount() - 1);
        m_listMenu->removeAllChildren();
        m_rowIds.clear();
        m_rowHighlights.clear();
        auto& inbox = QuickInbox::get();
        bool const animate = m_rowAnim && m_motion && m_open;
        m_rowAnim = false;

        if (!inbox.loggedIn()) {
            showEmpty(tx("Inicia sesion para ver tus mensajes", "Log in to see your messages"));
            paintPager();
            return;
        }

        auto rows = pageRows();
        float const rowW = kInnerW - 6.f;
        int slot = 0;
        for (auto const& data : rows) {
            auto* face = CCNodeRGBA::create();
            face->setCascadeOpacityEnabled(true);
            face->setContentSize({rowW, kRowH});

            bool const selected = m_tab == 0 ? data.id == m_selectedNotif : data.id == m_selectedThread;
            auto* highlight = CCLayerColor::create({255, 220, 120, 255}, rowW, kRowH);
            highlight->setOpacity(selected ? 70 : 0);
            face->addChild(highlight, 0);
            auto* accent = CCLayerColor::create({255, 214, 90, 255}, 2.f, kRowH - 6.f);
            accent->setPosition({1.f, 3.f});
            accent->setOpacity(selected ? 255 : 0);
            face->addChild(accent, 1);
            m_rowHighlights.push_back({highlight, accent});

            if (auto* glyph = icon(data.icon, data.fallback, 13.f)) {
                glyph->setPosition({13.f, kRowH * 0.5f});
                face->addChild(glyph, 2);
            }
            float const rightW = 46.f;
            if (auto* title = CCLabelBMFont::create(data.title.c_str(), "chatFont.fnt")) {
                title->setAnchorPoint({0.f, 0.5f});
                title->setPosition({25.f, 14.f});
                title->setScale(0.44f);
                paimon::ui::shrinkLabelToFit(title, rowW - 25.f - rightW);
                if (data.fresh || data.unread > 0) title->setColor({255, 255, 255});
                else title->setColor({245, 235, 225});
                face->addChild(title, 2);
            }
            if (!data.sub.empty()) {
                if (auto* sub = CCLabelBMFont::create(data.sub.c_str(), "chatFont.fnt")) {
                    sub->setAnchorPoint({0.f, 0.5f});
                    sub->setPosition({25.f, 5.5f});
                    sub->setScale(0.32f);
                    sub->setColor(kZeroColor);
                    paimon::ui::shrinkLabelToFit(sub, rowW - 25.f - rightW);
                    face->addChild(sub, 2);
                }
            }
            if (!data.age.empty()) {
                if (auto* age = CCLabelBMFont::create(data.age.c_str(), "chatFont.fnt")) {
                    age->setAnchorPoint({1.f, 0.5f});
                    age->setPosition({rowW - 6.f, 14.5f});
                    age->setScale(0.3f);
                    age->setColor({255, 225, 180});
                    paimon::ui::shrinkLabelToFit(age, rightW - 4.f);
                    face->addChild(age, 2);
                }
            }
            if (data.unread > 0 || data.fresh) {
                if (auto* dot = icon("paim_dock_badge.png"_spr, "uiDot_001.png", data.unread > 0 ? 10.f : 7.f)) {
                    dot->setPosition({rowW - 11.f, 6.f});
                    face->addChild(dot, 3);
                    if (data.unread > 0) {
                        if (auto* count = CCLabelBMFont::create(
                                (data.unread > 9 ? std::string("9+") : std::to_string(data.unread)).c_str(), "bigFont.fnt")) {
                            CCSize const size = dot->getContentSize();
                            count->setPosition({size.width * 0.5f, size.height * 0.52f});
                            count->setScale(0.19f / std::max(0.001f, dot->getScale()));
                            dot->addChild(count);
                        }
                    }
                    if (m_motion) {
                        float const base = dot->getScale();
                        dot->runAction(CCRepeatForever::create(CCSequence::create(
                            CCEaseSineInOut::create(CCScaleTo::create(0.6f, base * 1.15f)),
                            CCEaseSineInOut::create(CCScaleTo::create(0.6f, base)),
                            nullptr
                        )));
                    }
                }
            }

            auto* item = CCMenuItemSpriteExtra::create(face, this, menu_selector(StatusDock::onPick));
            if (!item) continue;
            item->setTag(slot);
            item->m_scaleMultiplier = 1.03f;
            CCPoint const home{kPad + kInnerW * 0.5f, kListTop - kRowH * (static_cast<float>(slot) + 0.5f)};
            item->setPosition(home);
            if (animate) {
                float const delay = 0.035f * static_cast<float>(slot) + (m_reveal < 0.3f ? 0.12f : 0.f);
                float const dx = m_rowAnimDir == 0 ? 0.f : 26.f * static_cast<float>(m_rowAnimDir);
                item->setPosition(home + CCPoint{dx, m_rowAnimDir == 0 ? -6.f : 0.f});
                item->setOpacity(0);
                item->runAction(CCSequence::create(
                    CCDelayTime::create(delay),
                    CCSpawn::create(
                        CCEaseExponentialOut::create(CCMoveTo::create(0.34f, home)),
                        CCFadeIn::create(0.2f),
                        nullptr
                    ),
                    nullptr
                ));
            }
            m_listMenu->addChild(item);
            m_rowIds.push_back(data.id);
            ++slot;
        }

        if (slot == 0) {
            char const* text = inbox.loadingList()
                ? ""
                : (m_tab == 0 ? tx("Sin avisos nuevos", "No new alerts")
                    : m_tab == 1 ? tx("Sin grupos", "No groups")
                                 : tx("Sin mensajes directos", "No direct messages"));
            showEmpty(text);
        } else if (m_empty) {
            m_empty->setVisible(false);
        }
        paintPager();
        m_listMenu->setTouchPriority(-220);
    }

    void showEmpty(char const* text) {
        if (!m_empty) return;
        m_empty->setVisible(text && text[0]);
        m_empty->setString(text ? text : "");
        m_empty->setScale(0.36f);
        paimon::ui::shrinkLabelToFit(m_empty, kInnerW - 30.f);
    }

    void paintPager() {
        int const pages = pageCount();
        if (m_pageLabel) {
            std::string text = std::to_string(m_page + 1) + "/" + std::to_string(pages);
            m_pageLabel->setString(text.c_str());
            m_pageLabel->setOpacity(pages > 1 ? 255 : 120);
        }
        auto paint = [](CCMenuItemSpriteExtra* item, bool on) {
            if (!item) return;
            item->setEnabled(on);
            if (auto* image = static_cast<CCNode*>(item->getNormalImage())) {
                if (auto* children = image->getChildren(); children && children->count() > 0) {
                    if (auto* sprite = geode::cast::typeinfo_cast<CCSprite*>(children->objectAtIndex(0))) sprite->setOpacity(on ? 255 : 70);
                }
            }
        };
        paint(m_prevPage, m_page > 0);
        paint(m_nextPage, m_page + 1 < pages);
    }

    void paintSelection() {
        for (size_t i = 0; i < m_rowHighlights.size() && i < m_rowIds.size(); ++i) {
            bool const selected = m_tab == 0 ? m_rowIds[i] == m_selectedNotif : m_rowIds[i] == m_selectedThread;
            auto [highlight, accent] = m_rowHighlights[i];
            if (highlight) {
                highlight->stopAllActions();
                highlight->runAction(CCFadeTo::create(0.15f, selected ? 70 : 0));
            }
            if (accent) {
                accent->stopAllActions();
                accent->runAction(CCFadeTo::create(0.15f, selected ? 255 : 0));
            }
        }
    }

    // ---- detail (selected alert body or the latest lines of a chat) ----------------------

    struct DetailLine {
        std::string text;
        ccColor3B color{255, 255, 255};
        float anchor = 0.f;
    };

    void refreshDetail() {
        auto& inbox = QuickInbox::get();
        std::vector<DetailLine> lines;
        std::string body;
        ccColor3B bodyColor{255, 255, 255};

        std::string const& status = inbox.status();
        bool const sent = status == "Enviado" || status == "Sent";
        if (!status.empty() && (inbox.sending() || inbox.lines().empty() || sent)) {
            body = status;
            bodyColor = sent ? ccColor3B{140, 255, 160} : inbox.sending() ? kCPColor : ccColor3B{255, 170, 150};
        }
        if (sent && !m_clearedSent && m_reply) {
            m_reply->setString("");
            m_clearedSent = true;
        }
        if (!sent) m_clearedSent = false;

        if (body.empty()) {
            if (!inbox.loggedIn()) {
                body = tx("El volumen funciona sin cuenta", "Volume works without an account");
                bodyColor = kZeroColor;
            } else if (m_tab == 0) {
                for (auto const& note : inbox.notifications()) {
                    if (note.id != m_selectedNotif) continue;
                    body = note.body.empty() ? note.title : note.body;
                    break;
                }
                if (body.empty()) {
                    body = tx("Toca un aviso para leerlo", "Tap an alert to read it");
                    bodyColor = kZeroColor;
                }
            } else if (m_selectedThread <= 0) {
                body = m_tab == 1
                    ? tx("Elige un grupo para ver lo ultimo", "Pick a group to see the latest")
                    : tx("Elige un DM para ver lo ultimo", "Pick a DM to see the latest");
                bodyColor = kZeroColor;
            } else if (inbox.loadingThread()) {
                body = tx("Cargando conversacion...", "Loading conversation...");
                bodyColor = kCPColor;
            } else if (inbox.lines().empty()) {
                body = tx("Sin mensajes todavia", "No messages yet");
                bodyColor = kZeroColor;
            } else {
                int const me = GJAccountManager::sharedState() ? GJAccountManager::sharedState()->m_accountID : 0;
                auto const& all = inbox.lines();
                size_t const from = all.size() > 2 ? all.size() - 2 : 0;
                for (size_t i = from; i < all.size(); ++i) {
                    auto const& line = all[i];
                    DetailLine out;
                    out.text = line.text;
                    if (line.system) {
                        out.color = {255, 214, 140};
                        out.anchor = 0.5f;
                    } else if (me > 0 && line.accountID == me) {
                        out.text = std::string(tx("Tu: ", "You: ")) + line.text;
                        out.color = kCPColor;
                        out.anchor = 1.f;
                    }
                    lines.push_back(std::move(out));
                }
            }
        }

        std::string key = body;
        for (auto const& line : lines) key += "\n" + line.text;
        if (key == m_detailKey) {
            paintReply(m_open);
            return;
        }
        if (!m_detail) return;
        m_detailKey = key;
        m_detail->removeAllChildren();

        float const left = kPad + 8.f;
        float const width = kInnerW - 16.f;
        float const midY = kDetailTop - kDetailH * 0.5f;
        if (!lines.empty()) {
            float const top = lines.size() > 1 ? midY + 6.5f : midY;
            for (size_t i = 0; i < lines.size(); ++i) {
                auto const& line = lines[i];
                auto* label = CCLabelBMFont::create(line.text.c_str(), "chatFont.fnt");
                if (!label) continue;
                label->setAnchorPoint({line.anchor, 0.5f});
                label->setScale(0.42f);
                paimon::ui::shrinkLabelToFit(label, width);
                label->setColor(line.color);
                label->setPosition({left + width * line.anchor, top - 13.f * static_cast<float>(i)});
                m_detail->addChild(label);
            }
        } else if (!body.empty()) {
            auto* label = CCLabelBMFont::create(body.c_str(), "chatFont.fnt", width / 0.42f, kCCTextAlignmentLeft);
            if (label) {
                label->setAnchorPoint({0.f, 0.5f});
                label->setScale(0.42f);
                float const h = label->getContentSize().height * 0.42f;
                if (h > kDetailH - 6.f) label->setScale(std::max(0.26f, 0.42f * (kDetailH - 6.f) / h));
                label->setColor(bodyColor);
                label->setPosition({left, midY});
                m_detail->addChild(label);
            }
        }
        if (m_detailAnim && m_motion) {
            m_detail->stopAllActions();
            m_detail->setPosition({0.f, -5.f});
            m_detail->setOpacity(0);
            m_detail->runAction(CCSpawn::create(
                CCEaseExponentialOut::create(CCMoveTo::create(0.3f, {0.f, 0.f})),
                CCFadeIn::create(0.18f),
                nullptr
            ));
        } else {
            m_detail->setPosition({0.f, 0.f});
            m_detail->setOpacity(255);
        }
        m_detailAnim = false;
        paintReply(m_open);
    }

    // ---- state --------------------------------------------------------------------------

    CCNode* m_pillFace = nullptr;
    NineSlice* m_pillBg = nullptr;
    NineSlice* m_pillRim = nullptr;
    CCMenu* m_pillMenu = nullptr;
    CCMenuItemSpriteExtra* m_pillItem = nullptr;
    CCSprite* m_launchIcon = nullptr;
    CCSprite* m_launchGlow = nullptr;
    CCNode* m_bell = nullptr;
    CCSprite* m_badge = nullptr;
    CCLabelBMFont* m_badgeLabel = nullptr;
    CCLayerColor* m_divider = nullptr;
    WifiGlyph* m_wifi = nullptr;
    BatteryGlyph* m_battery = nullptr;
    CCSprite* m_pc = nullptr;
    float m_pillW = 120.f;
    float m_launchScale = 1.f;
    float m_badgeScale = 1.f;
    float m_glowAlpha = 0.f;
    float m_bellIdle = 0.f;

    CCNode* m_panel = nullptr;
    CCClippingNode* m_clip = nullptr;
    PaimonDrawNode* m_stencil = nullptr;
    CCSprite* m_edge = nullptr;
    CCSprite* m_shadow = nullptr;
    CCNode* m_sections[6] = {};

    CCSprite* m_headerIcon = nullptr;
    CCMenu* m_headerMenu = nullptr;
    CCMenuItemSpriteExtra* m_refresh = nullptr;
    CCSprite* m_refreshIcon = nullptr;
    float m_refreshScale = 1.f;

    CCMenu* m_volumeMenu = nullptr;
    VolumeRow m_rows[3];

    CCMenu* m_tabsMenu = nullptr;
    NineSlice* m_tabGlow = nullptr;
    CCMenuItemSpriteExtra* m_tabs[3] = {};
    CCLabelBMFont* m_tabLabels[3] = {};
    CCSprite* m_tabIcons[3] = {};
    float m_tabIconScale[3] = {1.f, 1.f, 1.f};
    CCSprite* m_tabBadges[3] = {};
    CCLabelBMFont* m_tabBadgeLabels[3] = {};
    float m_tabBadgeScale = 1.f;
    int m_tabCounts[3] = {0, 0, 0};
    float m_tabX = 0.f;
    CCMenuItemSpriteExtra* m_prevPage = nullptr;
    CCMenuItemSpriteExtra* m_nextPage = nullptr;
    CCLabelBMFont* m_pageLabel = nullptr;

    CCMenu* m_listMenu = nullptr;
    CCLabelBMFont* m_empty = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    std::vector<int> m_rowIds;
    std::vector<std::pair<CCLayerColor*, CCLayerColor*>> m_rowHighlights;

    CCNodeRGBA* m_detail = nullptr;
    std::string m_detailKey = "\x01";

    CCMenu* m_inputMenu = nullptr;
    TextInput* m_reply = nullptr;
    std::string m_replyHint;
    CCMenuItemSpriteExtra* m_send = nullptr;
    NineSlice* m_sendPlate = nullptr;
    CCSprite* m_sendIcon = nullptr;
    CCPoint m_sendHome{13.f, 11.f};

    bool m_open = false;
    bool m_motion = true;
    float m_shown = 0.f;
    float m_vel = 0.f;
    float m_goal = 0.f;
    float m_time = 0.f;
    float m_reveal = 0.f;
    float m_poll = 4.5f;
    float m_ephemeralAge = 0.f;
    int m_inboxListener = 0;
    std::mutex m_deviceMutex;
    PowerInfo m_cachedPower;
    RadioInfo m_cachedRadio;
    SystemVolume m_cachedSystem;
    std::atomic<bool> m_pollStop{false};
    std::thread m_pollThread;
    float m_writeGate = 0.f;
    int m_drag = -1;
    int m_unread = 0;
    bool m_dirty = false;
    bool m_rowAnim = false;
    int m_rowAnimDir = 0;
    bool m_detailAnim = false;
    bool m_clearedSent = false;
    int m_tab = 0;
    int m_page = 0;
    int m_selectedThread = 0;
    int m_selectedNotif = 0;
};

} // namespace

CCNode* paimon::statusdock::createDock() {
    return StatusDock::create();
}

void paimon::statusdock::relayoutDock(CCNode* node) {
    if (!node || paimon::peekNodeID(node) != "paimon-status-dock"_spr) return;
    if (auto* dock = typeinfo_cast<StatusDock*>(node)) dock->relayout();
}

CCNode* paimon::statusdock::findDockIn(CCNode* root) {
    if (!root) return nullptr;
    if (auto* dock = typeinfo_cast<StatusDock*>(root); dock && paimon::peekNodeID(dock) == "paimon-status-dock"_spr) {
        return dock;
    }
    CCNode* found = nullptr;
    paimon::forEachChild(root, [&](CCNode* obj) -> bool {
        if (auto* hit = findDockIn(obj)) {
            found = hit;
            return false;
        }
        return true;
    });
    return found;
}

bool paimon::statusdock::dockPanelOpen(CCNode* node) {
    if (!node || paimon::peekNodeID(node) != "paimon-status-dock"_spr) return false;
    auto* dock = typeinfo_cast<StatusDock*>(node);
    return dock && dock->panelOpen();
}

void paimon::statusdock::setDockPanelOpen(CCNode* node, bool open) {
    if (!node || paimon::peekNodeID(node) != "paimon-status-dock"_spr) return;
    auto* dock = typeinfo_cast<StatusDock*>(node);
    if (!dock) return;
    if (open) {
        node->setVisible(true);
        dock->openDockPanel();
    } else {
        dock->closeDockPanel();
    }
}
