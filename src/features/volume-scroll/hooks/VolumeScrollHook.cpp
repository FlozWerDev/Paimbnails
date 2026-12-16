#include <Geode/Geode.hpp>
#include <Geode/modify/CCMouseDispatcher.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/utils/Keyboard.hpp>

#include "../services/VolumeScrollManager.hpp"
#include "../../gestures/GestureManager.hpp"
#include "../../../utils/ExtendedKeybind.hpp"
#include "../../../utils/Debug.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../status-dock/DeviceStatus.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#ifdef GEODE_IS_WINDOWS
// getasynckeystate re-syncs modifiers after focus loss drops release events.
    #include <windows.h>
#endif

using namespace geode::prelude;
using namespace cocos2d;
using paimon::volscroll::VolumeKind;
using paimon::volscroll::VolumeScrollManager;

// lets quickhubkeybind cancel ctrl-hold when ctrl+scroll changes volume.

namespace paimon::quickhub {
    void notifyVolumeScrollUsed();
}

namespace paimon::pausezoom {
    void dispatchScroll(float y, float x);
}

namespace {
constexpr float kVolumeStep = 0.05f;

// modifier state is updated by both keybind and keyboard listeners.
    bool g_ctrlDown  = false;
    bool g_shiftDown = false;
    bool g_altDown   = false;

    std::unordered_set<int> g_keysDown;

    constexpr char const* kMusicGameKey   = "volume-music-mod-game";
    constexpr char const* kSFXGameKey     = "volume-sfx-mod-game";
    constexpr char const* kMusicEditorKey = "volume-music-mod-editor";
    constexpr char const* kSFXEditorKey   = "volume-sfx-mod-editor";
    constexpr char const* kSystemGameKey   = "volume-system-mod-game";
    constexpr char const* kSystemEditorKey = "volume-system-mod-editor";

    // the Wine/system channel only matches while the OS mixer is reachable.
    bool systemVolumeAvailable() {
        return paimon::statusdock::readSystemVolume().available;
    }

    bool isInEditor() {
        auto* director = CCDirector::get();
        if (!director) return false;
        auto* scene = director->getRunningScene();
        if (!scene) return false;
        return scene->getChildByType<LevelEditorLayer>(0) != nullptr;
    }

    Keybind getKeybind(char const* key) {
        auto* mod = Mod::get();
        if (!mod || !mod->hasSetting(key)) return {};
        auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(mod->getSetting(key));
        if (!setting) return {};
        auto const& binds = setting->getValue();
        if (binds.empty()) return {};
        return binds.front();
    }

    bool isModifierKey(enumKeyCodes k) {
        switch (k) {
            case KEY_Control: case KEY_LeftControl: case KEY_RightContol:
            case KEY_Shift:   case KEY_LeftShift:   case KEY_RightShift:
            case KEY_Alt:     case KEY_LeftMenu:    case KEY_RightMenu:
                return true;
            default:
                return false;
        }
    }

    KeyboardModifier currentModifiers() {
        uint8_t m = KeyboardModifier::None;
        if (g_ctrlDown)  m |= KeyboardModifier::Control;
        if (g_shiftDown) m |= KeyboardModifier::Shift;
        if (g_altDown)   m |= KeyboardModifier::Alt;
        return KeyboardModifier(m);
    }

    KeyboardModifier keyToModifier(enumKeyCodes k) {
        switch (k) {
            case KEY_Control: case KEY_LeftControl: case KEY_RightContol:
                return KeyboardModifier::Control;
            case KEY_Shift: case KEY_LeftShift: case KEY_RightShift:
                return KeyboardModifier::Shift;
            case KEY_Alt: case KEY_LeftMenu: case KEY_RightMenu:
                return KeyboardModifier::Alt;
            default: return KeyboardModifier::None;
        }
    }

    // normalize geode's bind shapes, then require its key and modifier subset.
    bool isKeybindActive(Keybind bind) {
        auto extra = keyToModifier(bind.key);
        if (extra != KeyboardModifier::None) {
            bind.modifiers = bind.modifiers | extra;
            bind.key = KEY_None;
        }

        if (bind.key == KEY_None && bind.modifiers == KeyboardModifier::None) {
            return false;
        }

        auto cur = currentModifiers();

        if (bind.key != KEY_None) {
            if (g_keysDown.count(static_cast<int>(bind.key)) == 0) {
                return false;
            }
        }

        if ((cur.value & bind.modifiers.value) != bind.modifiers.value) {
            return false;
        }

        return true;
    }

    // re-sync modifiers from the os on windows; no-op elsewhere.
    void resyncModifiersFromOS() {
#ifdef GEODE_IS_WINDOWS
        g_ctrlDown  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        g_shiftDown = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
        g_altDown   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
#endif
    }

    // whether the current-context music/sfx/system bind is held.
    bool matchVolumeGesture(VolumeKind& outKind) {
        bool editor = isInEditor();
        char const* musicKey  = editor ? kMusicEditorKey  : kMusicGameKey;
        char const* sfxKey    = editor ? kSFXEditorKey    : kSFXGameKey;
        char const* systemKey = editor ? kSystemEditorKey : kSystemGameKey;

        Keybind musicBind  = getKeybind(musicKey);
        Keybind sfxBind    = getKeybind(sfxKey);
        Keybind systemBind = getKeybind(systemKey);
        auto musicExt  = paimon::keybinds::loadExtendedKeybind(musicKey);
        auto sfxExt    = paimon::keybinds::loadExtendedKeybind(sfxKey);
        auto systemExt = paimon::keybinds::loadExtendedKeybind(systemKey);

        if (isKeybindActive(musicBind) || paimon::keybinds::isExtendedHeld(musicExt)) {
            outKind = VolumeKind::Music;
            return true;
        }
        if (isKeybindActive(sfxBind) || paimon::keybinds::isExtendedHeld(sfxExt)) {
            outKind = VolumeKind::SFX;
            return true;
        }
        if ((isKeybindActive(systemBind) || paimon::keybinds::isExtendedHeld(systemExt))
            && systemVolumeAvailable()) {
            outKind = VolumeKind::System;
            return true;
        }
        return false;
    }
}

namespace paimon::volscroll {
    void onModifierKeysChanged(bool shft, bool ctrl, bool alt, bool cmd) {
#ifdef GEODE_IS_MACOS
        g_ctrlDown = ctrl || cmd;
#else
        (void)cmd;
        g_ctrlDown = ctrl;
#endif
        g_shiftDown = shft;
        g_altDown   = alt;
    }

    // smooth-scroll reads this to bypass momentum on volume gestures.
    bool isVolumeGestureActive() {
        if (!paimon::modules::isEnabled("paimbnails.volumescroll.global")) return false;
        resyncModifiersFromOS();
        VolumeKind kind;
        return matchVolumeGesture(kind);
    }
}

$execute {
    KeyboardInputEvent().listen(+[](KeyboardInputData& data) {
        uint8_t m = data.modifiers.value;
        g_ctrlDown  = (m & uint8_t(KeyboardModifier::Control)) != 0;
        g_shiftDown = (m & uint8_t(KeyboardModifier::Shift))   != 0;
        g_altDown   = (m & uint8_t(KeyboardModifier::Alt))     != 0;

        if (!isModifierKey(data.key)) {
            switch (data.action) {
                case KeyboardInputData::Action::Press:
                case KeyboardInputData::Action::Repeat:
                    g_keysDown.insert(static_cast<int>(data.key));
                    break;
                case KeyboardInputData::Action::Release:
                    g_keysDown.erase(static_cast<int>(data.key));
                    break;
            }
        }
    return false;
    }).leak();

    MouseInputEvent().listen(+[](MouseInputData& data) {
        uint8_t m = data.modifiers.value;
        g_ctrlDown  = (m & uint8_t(KeyboardModifier::Control)) != 0;
        g_shiftDown = (m & uint8_t(KeyboardModifier::Shift))   != 0;
        g_altDown   = (m & uint8_t(KeyboardModifier::Alt))     != 0;
        return false;
    }).leak();
}

// hookable on desktop; on ios it is inlined, so the touch gestures below cover mobile.

#if defined(GEODE_IS_DESKTOP)
class $modify(PaimonVolumeScrollMouseHook, CCMouseDispatcher) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("cocos2d::CCMouseDispatcher::dispatchScrollMSG",
                                       geode::Priority::Early);
    }

    bool dispatchScrollMSG(float y, float x) {
        auto passthrough = [&]() -> bool {
            return CCMouseDispatcher::dispatchScrollMSG(y, x);
        };

        auto notOurs = [&]() -> bool {
            (void)paimon::keybinds::dispatchScrollAsTrigger(
                static_cast<double>(y),
                static_cast<double>(geode::utils::getInputTimestamp())
            );
            return passthrough();
        };

        if (y == 0.f) return passthrough();

        // let extendedkeybind capture scroll while a recording popup is open.
        if (paimon::keybinds::hasScrollCaptor()) {
            auto const& captor = paimon::keybinds::currentScrollCaptor();
            if (captor) {
                bool consumed = captor(static_cast<double>(y),
                                       paimon::keybinds::currentModifiers());
                if (consumed) return true;
            }
        }

        if (!paimon::modules::isEnabled("paimbnails.volumescroll.global")) return notOurs();

        // refresh os modifiers here, so dropped releases can't fake volume scroll.
        resyncModifiersFromOS();

        bool editor = isInEditor();
        char const* musicKey  = editor ? kMusicEditorKey  : kMusicGameKey;
        char const* sfxKey    = editor ? kSFXEditorKey    : kSFXGameKey;
        char const* systemKey = editor ? kSystemEditorKey : kSystemGameKey;

        Keybind musicBind  = getKeybind(musicKey);
        Keybind sfxBind    = getKeybind(sfxKey);
        Keybind systemBind = getKeybind(systemKey);

        auto musicExt  = paimon::keybinds::loadExtendedKeybind(musicKey);
        auto sfxExt    = paimon::keybinds::loadExtendedKeybind(sfxKey);
        auto systemExt = paimon::keybinds::loadExtendedKeybind(systemKey);

        VolumeKind kind;
        bool match = false;
        if (isKeybindActive(musicBind) || paimon::keybinds::isExtendedHeld(musicExt)) {
            kind = VolumeKind::Music;
            match = true;
        } else if (isKeybindActive(sfxBind) || paimon::keybinds::isExtendedHeld(sfxExt)) {
            kind = VolumeKind::SFX;
            match = true;
        } else if ((isKeybindActive(systemBind) || paimon::keybinds::isExtendedHeld(systemExt))
            && systemVolumeAvailable()) {
            kind = VolumeKind::System;
            match = true;
        }

        if (!match) return notOurs();

        PaimonDebug::log("[VolScroll] consuming scroll: kind={} y={} editor={} state ctrl={} shift={} alt={}",
            kind == VolumeKind::Music ? "music" : kind == VolumeKind::SFX ? "sfx" : "system", y, editor,
            g_ctrlDown, g_shiftDown, g_altDown);

        const float delta = (y > 0.f) ? -kVolumeStep : +kVolumeStep;
        VolumeScrollManager::get().onScroll(kind, delta);

        if (g_ctrlDown) {
            paimon::quickhub::notifyVolumeScrollUsed();
        }
        return true;
    }
};

// late, so smooth-scroll momentum replays arrive normalized.
class $modify(PaimonPauseZoomMouseHook, CCMouseDispatcher) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre(
            "cocos2d::CCMouseDispatcher::dispatchScrollMSG",
            geode::Priority::Late
        );
    }

    bool dispatchScrollMSG(float y, float x) {
        paimon::pausezoom::dispatchScroll(y, x);
        return CCMouseDispatcher::dispatchScrollMSG(y, x);
    }
};
#endif

// Multi-finger drag adjusts audio volume; touches are observed (post, never
// consumed) in point space using persistent touch IDs, staying out of active gameplay.
#if defined(GEODE_IS_MOBILE)
#include <Geode/modify/CCEGLViewProtocol.hpp>
#include <utility>
#include <vector>

namespace {
// Deadzone and step sizes in Cocos UI points (independent of device DPI).
constexpr float kTouchDeadzonePt = 16.f;
constexpr float kTouchStepPt     = 14.f;

struct VolumeTouchState {
    std::vector<std::pair<int, CCPoint>> touches;
    bool baselineValid = false;
    CCPoint lastAvg{0.f, 0.f};
    float accMusic = 0.f;
    float accSFX   = 0.f;
};

VolumeTouchState g_volTouch;

bool volumeTouchAllowed() {
    if (!paimon::modules::isEnabled("paimbnails.volumescroll.global")) return false;
    if (auto* pl = PlayLayer::get()) {
        if (!pl->m_isPaused) return false;
    }
    return true;
}

void volumeTouchReset() {
    g_volTouch.touches.clear();
    g_volTouch.baselineValid = false;
    g_volTouch.accMusic = 0.f;
    g_volTouch.accSFX = 0.f;
}

CCPoint volumeCentroid(std::vector<std::pair<int, CCPoint>> const& pts) {
    if (pts.empty()) return CCPointZero;
    float sx = 0.f, sy = 0.f;
    for (auto const& [id, pt] : pts) {
        sx += pt.x;
        sy += pt.y;
    }
    float const inv = 1.f / static_cast<float>(pts.size());
    return {sx * inv, sy * inv};
}

void volumeTouchPush(VolumeKind kind, float deltaPt, float& acc) {
    float const sens = std::clamp(
        paimon::gestures::GestureManager::get().comfort().swipeSensitivity, 0.5f, 2.0f);
    float const stepPt = kTouchStepPt / sens;
    acc += deltaPt;
    float sign = (acc < 0.f) ? -1.f : 1.f;
    float over = std::fabs(acc) - kTouchDeadzonePt;
    if (over < stepPt) return;
    float steps = std::floor(over / stepPt);
    VolumeScrollManager::get().onScroll(kind, sign * steps * kVolumeStep);
    acc = sign * (kTouchDeadzonePt + (over - steps * stepPt));
}

bool matchDragBinding(paimon::gestures::GestureKind dragKind, int activeFingers, CCPoint delta, float& outAxis) {
    using GK = paimon::gestures::GestureKind;
    switch (dragKind) {
        case GK::Drag2FVertical:
            if (activeFingers == 2) { outAxis = delta.y; return true; }
            return false;
        case GK::Drag2FHorizontal:
            if (activeFingers == 2) { outAxis = delta.x; return true; }
            return false;
        case GK::Drag3FVertical:
            if (activeFingers == 3) { outAxis = delta.y; return true; }
            return false;
        case GK::Drag3FHorizontal:
            if (activeFingers == 3) { outAxis = delta.x; return true; }
            return false;
        default:
            return false;
    }
}
}

class $modify(VolumeScrollTouchView, CCEGLViewProtocol) {
    static void onModify(auto& self) {
        // gameplay first: touches are observed, never consumed.
        (void)self.setHookPriorityPost("cocos2d::CCEGLViewProtocol::handleTouchesBegin", geode::Priority::Normal);
        (void)self.setHookPriorityPost("cocos2d::CCEGLViewProtocol::handleTouchesMove", geode::Priority::Normal);
        (void)self.setHookPriorityPost("cocos2d::CCEGLViewProtocol::handleTouchesEnd", geode::Priority::Normal);
        (void)self.setHookPriorityPost("cocos2d::CCEGLViewProtocol::handleTouchesCancel", geode::Priority::Normal);
    }

    void handleTouchesBegin(int num, int ids[], float xs[], float ys[], double timestamp) {
        CCEGLViewProtocol::handleTouchesBegin(num, ids, xs, ys, timestamp);
        if (num <= 0 || !ids || !xs || !ys) return;
        for (int i = 0; i < num; ++i) {
            CCPoint pt = paimon::gestures::GestureManager::viewPixelsToPoint(xs[i], ys[i]);
            auto it = std::find_if(g_volTouch.touches.begin(), g_volTouch.touches.end(),
                [id = ids[i]](auto const& e) { return e.first == id; });
            if (it != g_volTouch.touches.end()) it->second = pt;
            else g_volTouch.touches.push_back({ids[i], pt});
        }
        g_volTouch.baselineValid = false;
        g_volTouch.accMusic = 0.f;
        g_volTouch.accSFX = 0.f;
    }

    void handleTouchesMove(int num, int ids[], float xs[], float ys[], double timestamp) {
        CCEGLViewProtocol::handleTouchesMove(num, ids, xs, ys, timestamp);
        if (num <= 0 || !ids || !xs || !ys) return;

        for (int i = 0; i < num; ++i) {
            CCPoint pt = paimon::gestures::GestureManager::viewPixelsToPoint(xs[i], ys[i]);
            for (auto& [id, p] : g_volTouch.touches) {
                if (id == ids[i]) { p = pt; break; }
            }
        }

        int const fingers = static_cast<int>(g_volTouch.touches.size());
        if (fingers < 2) {
            g_volTouch.baselineValid = false;
            return;
        }
        if (!volumeTouchAllowed()) {
            g_volTouch.baselineValid = false;
            return;
        }

        auto& gm = paimon::gestures::GestureManager::get();
        auto const musicKind = gm.getBinding(paimon::gestures::GestureActionId::VolumeMusic);
        auto const sfxKind   = gm.getBinding(paimon::gestures::GestureActionId::VolumeSFX);

        CCPoint avg = volumeCentroid(g_volTouch.touches);
        if (!g_volTouch.baselineValid) {
            g_volTouch.baselineValid = true;
            g_volTouch.lastAvg = avg;
            return;
        }

        CCPoint delta{avg.x - g_volTouch.lastAvg.x, avg.y - g_volTouch.lastAvg.y};
        g_volTouch.lastAvg = avg;

        float musicDelta = 0.f;
        if (matchDragBinding(musicKind, fingers, delta, musicDelta)) {
            volumeTouchPush(VolumeKind::Music, musicDelta, g_volTouch.accMusic);
        }
        float sfxDelta = 0.f;
        if (matchDragBinding(sfxKind, fingers, delta, sfxDelta)) {
            volumeTouchPush(VolumeKind::SFX, sfxDelta, g_volTouch.accSFX);
        }
    }

    void handleTouchesEnd(int num, int ids[], float xs[], float ys[], double timestamp) {
        CCEGLViewProtocol::handleTouchesEnd(num, ids, xs, ys, timestamp);
        if (num > 0 && ids) {
            for (int i = 0; i < num; ++i) {
                std::erase_if(g_volTouch.touches, [id = ids[i]](auto const& e) { return e.first == id; });
            }
        } else {
            g_volTouch.touches.clear();
        }
        g_volTouch.baselineValid = false;
        g_volTouch.accMusic = 0.f;
        g_volTouch.accSFX = 0.f;
    }

    void handleTouchesCancel(int num, int ids[], float xs[], float ys[], double timestamp) {
        CCEGLViewProtocol::handleTouchesCancel(num, ids, xs, ys, timestamp);
        volumeTouchReset();
    }
};
#endif // defined(geode_is_mobile)


class VolumeScrollTickerNode : public CCNode {
    CCScene* m_lastScene = nullptr;
public:
    static VolumeScrollTickerNode* create() {
        auto ret = new VolumeScrollTickerNode();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("paimon-volume-scroll-ticker"_spr);
        return true;
    }
    void update(float dt) override {
        auto& mgr = VolumeScrollManager::get();
        mgr.update(dt);
        auto* scene = CCDirector::get()->getRunningScene();
        if (scene != m_lastScene) {
            m_lastScene = scene;
            mgr.onSceneChange();
        }
    }
};

static Ref<VolumeScrollTickerNode>& s_volumeScrollTicker = *new Ref<VolumeScrollTickerNode>();

void initVolumeScrollTicker() {
    if (s_volumeScrollTicker) return;
    auto* director = CCDirector::get();
    if (!director) return;
    auto* scheduler = director->getScheduler();
    if (!scheduler) return;
    s_volumeScrollTicker = VolumeScrollTickerNode::create();
    if (!s_volumeScrollTicker) return;
    scheduler->scheduleUpdateForTarget(s_volumeScrollTicker.data(), 0, false);
    log::info("[VolumeScroll] Ticker initialized");
}

void shutdownVolumeScrollTicker() {
    if (!s_volumeScrollTicker) return;
    if (auto* director = CCDirector::get()) {
        if (auto* scheduler = director->getScheduler()) {
            scheduler->unscheduleUpdateForTarget(s_volumeScrollTicker.data());
        }
    }
    VolumeScrollManager::get().releaseSharedResources();
    (void)s_volumeScrollTicker.take();
}

$on_game(Exiting) {
    shutdownVolumeScrollTicker();
}
