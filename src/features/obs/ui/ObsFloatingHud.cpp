#include "ObsFloatingHud.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::obs {

namespace {

constexpr char const* kHudNodeId = "paimon-obs-floating-hud";

struct HudOverlayState {
    SafeNodeHandle<CCNode> root;
    SafeNodeHandle<CCLayerColor> dot;
    SafeNodeHandle<CCLabelBMFont> label;
    std::chrono::steady_clock::time_point clipBannerUntil{};
    std::string clipBannerText;
};

HudOverlayState& hudState() {
    static auto* s = new HudOverlayState();
    return *s;
}

std::string formatDuration(double sec) {
    int total = std::max(0, static_cast<int>(sec));
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    if (h > 0) return fmt::format("{:02}:{:02}:{:02}", h, m, s);
    return fmt::format("{:02}:{:02}", m, s);
}

CCNode* ensureHudNode() {
    auto* dir = CCDirector::get();
    if (!dir) return nullptr;
    auto* notif = dir->getNotificationNode();
    if (!notif) return nullptr;

    auto& st = hudState();
    if (auto* existing = st.root.get()) {
        if (existing->getParent() == notif) return existing;
    }
    if (auto* found = notif->getChildByID(kHudNodeId)) {
        st.root = found;
        return found;
    }

    auto* pill = CCNode::create();
    pill->setID(kHudNodeId);
    pill->setContentSize({124.f, 18.f});
    pill->setAnchorPoint({0.5f, 0.5f});

    auto* bg = geode::NineSlice::create("square02b_001.png");
    if (bg) {
        bg->setContentSize({124.f, 18.f});
        bg->setColor({10, 12, 18});
        bg->setOpacity(190);
        bg->setPosition({62.f, 9.f});
        pill->addChild(bg, 0);
    }

    auto* dot = CCLayerColor::create({235, 65, 65, 255}, 7.f, 7.f);
    dot->setPosition({7.f, 5.5f});
    pill->addChild(dot, 1);

    auto* lbl = CCLabelBMFont::create("OBS", "bigFont.fnt");
    lbl->setScale(0.28f);
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({18.f, 9.5f});
    pill->addChild(lbl, 1);

    notif->addChild(pill, 900);
    st.root = pill;
    st.dot = dot;
    st.label = lbl;
    return pill;
}

} // namespace

void ObsFloatingHud::notifyClipSaved(ObsClipMetadata const& clip) {
    auto& st = hudState();
    st.clipBannerText = fmt::format("CLIP {}% ({})", clip.percent, clip.triggerReason);
    st.clipBannerUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
}

void ObsFloatingHud::updateTelemetry(ObsTelemetry const& tel, int corner) {
    auto* pill = ensureHudNode();
    if (!pill) return;

    auto* dir = CCDirector::get();
    auto win = dir ? dir->getWinSize() : CCSize{569.f, 320.f};
    constexpr float padX = 70.f;
    constexpr float padY = 16.f;

    CCPoint pos{win.width - padX, win.height - padY};
    switch (corner) {
        case 0: pos = CCPoint(padX, win.height - padY); break;
        case 1: pos = CCPoint(win.width - padX, win.height - padY); break;
        case 2: pos = CCPoint(padX, padY); break;
        case 3: pos = CCPoint(win.width - padX, padY); break;
        default: break;
    }
    pill->setPosition(pos);
    pill->setVisible(true);

    auto& st = hudState();
    auto now = std::chrono::steady_clock::now();
    bool showClipBanner = now < st.clipBannerUntil && !st.clipBannerText.empty();

    double tSec = std::chrono::duration<double>(now.time_since_epoch()).count();
    GLubyte dotAlpha = 255;

    std::string text;
    ccColor3B dotCol{120, 210, 255};
    if (showClipBanner) {
        text = st.clipBannerText;
        dotCol = {110, 255, 140};
    } else if (tel.reconnecting) {
        text = fmt::format("RECONN #{}", tel.reconnectAttempts);
        dotCol = {255, 185, 70};
        dotAlpha = static_cast<GLubyte>(140.0 + 115.0 * std::sin(tSec * 8.0));
    } else if (tel.recording && tel.streaming) {
        text = fmt::format("REC+LIVE {}", formatDuration(tel.recordElapsedSec));
        dotCol = {255, 80, 80};
        dotAlpha = static_cast<GLubyte>(155.0 + 100.0 * std::sin(tSec * 5.0));
    } else if (tel.recording) {
        text = tel.paused
            ? fmt::format("PAUSED {}", formatDuration(tel.recordElapsedSec))
            : fmt::format("REC {}", formatDuration(tel.recordElapsedSec));
        dotCol = tel.paused ? ccColor3B{255, 200, 80} : ccColor3B{245, 70, 70};
        if (!tel.paused) {
            dotAlpha = static_cast<GLubyte>(155.0 + 100.0 * std::sin(tSec * 5.0));
        }
    } else if (tel.streaming) {
        text = fmt::format("LIVE {}", formatDuration(tel.streamElapsedSec));
        dotCol = {175, 110, 255};
        dotAlpha = static_cast<GLubyte>(155.0 + 100.0 * std::sin(tSec * 5.0));
    } else if (tel.replayActive) {
        text = fmt::format("REPLAY {:.0f}s", tel.replayBufferedSec);
        dotCol = {95, 225, 255};
    }

    if (!showClipBanner && tel.droppedFrames > 15) {
        text += fmt::format(" !{}", tel.droppedFrames);
    }

    if (auto* dot = st.dot.get()) {
        dot->setColor(dotCol);
        dot->setOpacity(dotAlpha);
    }
    if (auto* lbl = st.label.get()) {
        lbl->setString(text.c_str());
        float maxW = 98.f;
        float w = lbl->getContentSize().width;
        if (w > 0.f) lbl->setScale(std::min(0.28f, maxW / w));
    }
}

void ObsFloatingHud::hideIfIdle() {
    auto& st = hudState();
    if (auto* pill = st.root.get()) {
        bool showClipBanner = std::chrono::steady_clock::now() < st.clipBannerUntil;
        pill->setVisible(showClipBanner);
    }
}

void ObsFloatingHud::shutdown() {
    auto& st = hudState();
    if (auto* pill = st.root.get()) {
        pill->setVisible(false);
    }
    st.root = nullptr;
    st.dot = nullptr;
    st.label = nullptr;
    st.clipBannerText.clear();
}

} // namespace paimon::obs
