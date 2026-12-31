#include "TwitchChatOverlay.hpp"

#include "TwitchChatConfigPopup.hpp"
#include "../TwitchChatService.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/ui/OverlayManager.hpp>
#include <Geode/utils/Keyboard.hpp>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::twitch_chat {

namespace {

using paimon::loc::tx;

constexpr int kOverlayZOrder = 999150;
constexpr int kTouchPriorityPanel = -940;
constexpr int kTouchPriorityEmptyMenu = -955;
constexpr int kTouchPriorityHeaderMenu = -960;

constexpr float kCompactW = 195.f;
constexpr float kCompactH = 245.f;
constexpr float kExpandedW = 265.f;
constexpr float kExpandedH = 290.f;
constexpr float kMiniW = 148.f;
constexpr float kMiniH = 22.f;

constexpr float kHeaderH = 22.f;
constexpr float kPad = 5.f;
constexpr float kTextPadX = 5.f;
constexpr float kTextPadY = 4.f;
constexpr float kTextScale = 0.43f;
constexpr float kRefreshEvery = 0.16f;

constexpr size_t kPoolSize = 36;
constexpr size_t kMaxWrappedRows = 600;
constexpr size_t kMaxLinesPerEvent = 6;

constexpr char const* kSavedPosX = "twitch-chat-pos-x";
constexpr char const* kSavedPosY = "twitch-chat-pos-y";
constexpr char const* kSavedMinimized = "twitch-chat-minimized";
constexpr char const* kSavedExpanded = "twitch-chat-expanded";
constexpr char const* kSavedOpacity = "twitch-chat-opacity";

size_t utf8SafeCut(std::string const& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s.size();
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return cut;
}

size_t utf8CharCount(std::string_view s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

// Finds byte index corresponding to at most `maxChars` UTF-8 codepoints, preferring word boundary.
size_t findWrapSplit(std::string const& s, size_t start, size_t maxChars, bool& skippedSpace) {
    skippedSpace = false;
    size_t pos = start;
    size_t chars = 0;
    size_t lastSpace = std::string::npos;

    while (pos < s.size() && chars < maxChars) {
        unsigned char c = static_cast<unsigned char>(s[pos]);
        if (c == ' ') lastSpace = pos;
        size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (pos + step > s.size()) break;
        pos += step;
        ++chars;
    }

    if (pos >= s.size()) return s.size();
    if (lastSpace != std::string::npos && lastSpace > start + (pos - start) / 3) {
        skippedSpace = true;
        return lastSpace;
    }
    return pos;
}

CCMenuItemSpriteExtra* makePillButton(
    char const* text,
    ccColor3B bgColor,
    ccColor3B textColor,
    CCSize size,
    CCLabelBMFont** outLabel,
    std::function<void()> onClick
) {
    auto* body = CCNode::create();
    body->setContentSize(size);
    body->setAnchorPoint({0.5f, 0.5f});

    if (auto* bg = NineSlice::create("square02b_001.png")) {
        bg->setTag(10);
        bg->setScaleMultiplier(0.28f);
        bg->setContentSize(size);
        bg->setColor(bgColor);
        bg->setOpacity(225);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setPosition({0.f, 0.f});
        body->addChild(bg, 0);
    }

    auto* lbl = CCLabelBMFont::create(text, "bigFont.fnt");
    if (lbl) {
        lbl->setColor(textColor);
        lbl->limitLabelWidth(std::max(8.f, size.width - 4.f), 0.24f, 0.11f);
        lbl->setPosition({size.width * 0.5f, size.height * 0.5f + 0.5f});
        body->addChild(lbl, 1);
    }
    if (outLabel) *outLabel = lbl;

    return CCMenuItemExt::createSpriteExtra(
        body, [cb = std::move(onClick)](CCMenuItemSpriteExtra*) {
            if (cb) cb();
        }
    );
}

ccColor3B eventBodyColor(TwitchChatEvent const& ev) {
    switch (ev.kind) {
        case ChatEventKind::Message:
            return ev.isAction ? ccColor3B{ev.colorR, ev.colorG, ev.colorB} : ccColor3B{240, 242, 248};
        case ChatEventKind::Cheer:
            return {125, 232, 255};
        case ChatEventKind::Join:
            return {110, 238, 165};
        case ChatEventKind::Part:
            return {140, 148, 170};
        case ChatEventKind::Sub:
            return {212, 148, 255};
        case ChatEventKind::Raid:
            return {255, 206, 86};
        case ChatEventKind::Announcement:
            return {145, 200, 255};
        case ChatEventKind::System:
            return {195, 185, 215};
    }
    return {240, 242, 248};
}

} // namespace

TwitchChatOverlay* TwitchChatOverlay::s_instance = nullptr;

TwitchChatOverlay* TwitchChatOverlay::get() {
    return s_instance;
}

void TwitchChatOverlay::show() {
    if (paimon::isRuntimeShuttingDown()) return;
    TwitchChatService::get().setOverlayOpen(true);

    if (s_instance && s_instance->getParent()) {
        s_instance->setVisible(true);
        s_instance->refreshAppearance();
        s_instance->refreshMessages(true);
        return;
    }

    auto* ov = new TwitchChatOverlay();
    if (!ov->init()) {
        CC_SAFE_DELETE(ov);
        return;
    }
    ov->autorelease();

    if (auto* host = OverlayManager::get()) {
        host->addChild(ov, kOverlayZOrder);
    } else if (auto* scene = CCDirector::get()->getRunningScene()) {
        scene->addChild(ov, 99990);
    }
}

void TwitchChatOverlay::hide() {
    if (TwitchChatService::isInitialized()) {
        TwitchChatService::get().setOverlayOpen(false);
    }
    if (!s_instance) return;
    auto* inst = s_instance;
    s_instance = nullptr;
    inst->m_wheelListener.destroy();
    inst->unscheduleAllSelectors();
    if (inst->getParent()) {
        inst->removeFromParent();
    }
}

void TwitchChatOverlay::toggle() {
    if (s_instance && s_instance->getParent()) {
        hide();
    } else {
        show();
    }
}

void TwitchChatOverlay::reattachIfNeeded() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!TwitchChatService::isInitialized() || !TwitchChatService::get().isOverlayOpen()) return;
    if (s_instance && s_instance->getParent()) return;
    s_instance = nullptr;
    show();
}

void TwitchChatOverlay::resetToRightSide() {
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<double>(kSavedPosX, -1.0);
        mod->setSavedValue<double>(kSavedPosY, -1.0);
        (void)mod->saveData();
    }
    if (s_instance) {
        s_instance->applyDefaultRightPosition();
    }
}

void TwitchChatOverlay::refreshAppearance() {
    if (!s_instance) return;
    if (auto* mod = Mod::get()) {
        s_instance->m_opacity = static_cast<float>(std::clamp(
            mod->getSavedValue<double>(kSavedOpacity, 0.85), 0.30, 1.0));
    }
    s_instance->applyOpacity();
    s_instance->updateHeaderLabels();
    s_instance->refreshMessages(true);
}

bool TwitchChatOverlay::init() {
    if (!CCLayer::init()) return false;
    s_instance = this;
    setID("twitch-chat-overlay"_spr);

    auto const win = CCDirector::get()->getWinSize();
    this->setContentSize(win);
    this->setTouchEnabled(true);

    if (auto* mod = Mod::get()) {
        m_minimized = mod->getSavedValue<bool>(kSavedMinimized, false);
        m_expanded = mod->getSavedValue<bool>(kSavedExpanded, false);
        m_opacity = static_cast<float>(std::clamp(
            mod->getSavedValue<double>(kSavedOpacity, 0.85), 0.30, 1.0));
    }

    buildUI();
    rebuildLayout();
    loadPosition();
    applyOpacity();
    refreshMessages(true);

    WeakRef<TwitchChatOverlay> weak = this;
    m_wheelListener = ScrollWheelEvent().listen([weak](double, double yoff) {
        auto self = weak.lock();
        if (!self || !self->isVisible() || self->m_minimized || self->m_locked || yoff == 0.0) {
            return false;
        }
        if (!self->pointInsideViewport(geode::cocos::getMousePos())) return false;
        self->scrollBy(static_cast<float>(yoff) * (self->m_lineH * 2.5f));
        return true;
    });

    this->schedule(schedule_selector(TwitchChatOverlay::tick));
    return true;
}

void TwitchChatOverlay::onEnter() {
    CCLayer::onEnter();
    if (m_priorityScheduled) return;
    m_priorityScheduled = true;
    WeakRef<TwitchChatOverlay> weak = this;
    Loader::get()->queueInMainThread([weak] {
        auto self = weak.lock();
        if (!self || !self->getParent()) return;
        if (auto* dir = CCDirector::get()) {
            if (auto* td = dir->getTouchDispatcher()) {
                td->setPriority(kTouchPriorityPanel, self.data());
            }
        }
        if (self->m_emptyMenu) self->m_emptyMenu->setHandlerPriority(kTouchPriorityEmptyMenu);
        if (self->m_headerMenu) self->m_headerMenu->setHandlerPriority(kTouchPriorityHeaderMenu);
    });
}

void TwitchChatOverlay::onExit() {
    m_wheelListener.destroy();
    if (auto* dir = CCDirector::get()) {
        if (auto* td = dir->getTouchDispatcher()) {
            td->removeDelegate(this);
        }
    }
    if (s_instance == this) s_instance = nullptr;
    CCLayer::onExit();
}

void TwitchChatOverlay::registerWithTouchDispatcher() {
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, kTouchPriorityPanel, true);
}

void TwitchChatOverlay::buildUI() {
    if (auto* probe = CCLabelBMFont::create(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789[]():-_ ",
            "chatFont.fnt")) {
        float const w = probe->getContentSize().width * kTextScale;
        if (w > 10.f) m_avgCharW = (w / 70.f) * 1.08f;
        float const h = probe->getContentSize().height * kTextScale;
        if (h > 4.f) m_lineH = std::max(10.5f, h + 1.5f);
    }

    m_panel = CCNode::create();
    m_panel->setAnchorPoint({0.f, 0.f});
    m_panel->ignoreAnchorPointForPosition(false);
    this->addChild(m_panel, 1);

    m_bg = NineSlice::create("square02b_001.png");
    if (m_bg) {
        m_bg->setScaleMultiplier(0.38f);
        m_bg->setColor({14, 13, 22});
        m_bg->setAnchorPoint({0.f, 0.f});
        m_bg->setPosition({0.f, 0.f});
        m_panel->addChild(m_bg, 0);
    }

    m_headerBg = NineSlice::create("square02b_001.png");
    if (m_headerBg) {
        m_headerBg->setScaleMultiplier(0.32f);
        m_headerBg->setColor({36, 22, 66});
        m_headerBg->setAnchorPoint({0.f, 0.f});
        m_panel->addChild(m_headerBg, 1);
    }

    // Thin Twitch-purple accent bar below the header.
    m_accentBar = CCLayerColor::create({145, 70, 255, 235}, kCompactW, 1.5f);
    if (m_accentBar) {
        m_accentBar->ignoreAnchorPointForPosition(false);
        m_accentBar->setAnchorPoint({0.f, 0.f});
        m_panel->addChild(m_accentBar, 2);
    }

    m_viewportBg = NineSlice::create("square02b_001.png");
    if (m_viewportBg) {
        m_viewportBg->setScaleMultiplier(0.32f);
        m_viewportBg->setColor({9, 9, 16});
        m_viewportBg->setAnchorPoint({0.f, 0.f});
        m_panel->addChild(m_viewportBg, 1);
    }

    // Always construct ScissorClipNode with a valid stencil so Android never hits null-stencil crash.
    auto* stencil = CCLayerColor::create(
        {255, 255, 255, 255},
        kCompactW - kPad * 2.f,
        kCompactH - kHeaderH - kPad * 2.f
    );
    m_clip = ScissorClipNode::create(stencil);
    if (m_clip) {
        m_clip->setAnchorPoint({0.f, 0.f});
        m_clip->setPosition({kPad, kPad});
        m_panel->addChild(m_clip, 2);

        m_pool.reserve(kPoolSize);
        for (size_t i = 0; i < kPoolSize; ++i) {
            auto* prefix = paimon::ui::createUnicodeLabel("", "chatFont.fnt");
            auto* body = paimon::ui::createUnicodeLabel("", "chatFont.fnt");
            if (!prefix || !body) continue;
            prefix->setScale(kTextScale);
            prefix->setAnchorPoint({0.f, 0.f});
            prefix->setVisible(false);
            body->setScale(kTextScale);
            body->setAnchorPoint({0.f, 0.f});
            body->setVisible(false);
            m_clip->addChild(prefix, 1);
            m_clip->addChild(body, 1);
            m_pool.push_back({prefix, body, 0, 0.f});
        }
    }

    m_liveDot = CCDrawNode::create();
    m_panel->addChild(m_liveDot, 3);

    m_titleLabel = paimon::ui::createUnicodeLabel("Twitch", "goldFont.fnt");
    if (m_titleLabel) {
        m_titleLabel->setAnchorPoint({0.f, 0.5f});
        m_titleLabel->setLimitLabelWidth(76.f, 0.34f, 0.18f);
        m_panel->addChild(m_titleLabel, 3);
    }

    m_countLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_countLabel) {
        m_countLabel->setScale(0.38f);
        m_countLabel->setColor({192, 168, 255});
        m_countLabel->setAnchorPoint({0.f, 0.5f});
        m_panel->addChild(m_countLabel, 3);
    }

    m_headerMenu = CCMenu::create();
    m_headerMenu->setPosition({0.f, 0.f});
    m_panel->addChild(m_headerMenu, 4);

    m_cfgBtn = makePillButton(
        "#", {58, 38, 102}, {235, 225, 255}, {15.f, 14.f}, nullptr,
        [] { TwitchChatConfigPopup::open(); }
    );
    if (m_cfgBtn) m_headerMenu->addChild(m_cfgBtn);

    WeakRef<TwitchChatOverlay> weak = this;
    m_lockBtn = makePillButton(
        "L", {48, 44, 68}, {225, 225, 240}, {14.f, 14.f}, &m_lockLabel,
        [weak] {
            auto self = weak.lock();
            if (!self) return;
            self->m_locked = !self->m_locked;
            self->rebuildLayout();
        }
    );
    if (m_lockBtn) m_headerMenu->addChild(m_lockBtn);

    m_sizeBtn = makePillButton(
        m_expanded ? "-" : "+", {48, 44, 68}, {225, 225, 240}, {14.f, 14.f}, &m_sizeLabel,
        [weak] {
            auto self = weak.lock();
            if (!self) return;
            self->m_expanded = !self->m_expanded;
            if (auto* mod = Mod::get()) {
                mod->setSavedValue<bool>(kSavedExpanded, self->m_expanded);
                (void)mod->saveData();
            }
            self->rebuildLayout();
            self->refreshMessages(true);
        }
    );
    if (m_sizeBtn) m_headerMenu->addChild(m_sizeBtn);

    m_minBtn = makePillButton(
        m_minimized ? tx("Ver", "Show") : "_", {48, 44, 68}, {255, 225, 135}, {16.f, 14.f}, &m_minLabel,
        [weak] {
            auto self = weak.lock();
            if (!self) return;
            self->m_minimized = !self->m_minimized;
            if (auto* mod = Mod::get()) {
                mod->setSavedValue<bool>(kSavedMinimized, self->m_minimized);
                (void)mod->saveData();
            }
            self->rebuildLayout();
            if (!self->m_minimized) self->refreshMessages(true);
        }
    );
    if (m_minBtn) m_headerMenu->addChild(m_minBtn);

    m_closeBtn = makePillButton(
        "X", {118, 36, 48}, {255, 222, 225}, {14.f, 14.f}, nullptr,
        [] {
            Loader::get()->queueInMainThread([] {
                TwitchChatOverlay::hide();
            });
        }
    );
    if (m_closeBtn) m_headerMenu->addChild(m_closeBtn);

    m_emptyLabel = paimon::ui::createUnicodeLabel("", "chatFont.fnt");
    if (m_emptyLabel) {
        m_emptyLabel->setColor({175, 168, 198});
        m_emptyLabel->setScale(0.46f);
        m_emptyLabel->setAlignment(geode::Label::Alignment::Center);
        m_emptyLabel->setMaxWidth(kCompactW - 24.f);
        m_emptyLabel->setBreakWords(true);
        m_panel->addChild(m_emptyLabel, 3);
    }

    m_emptyMenu = CCMenu::create();
    m_emptyMenu->setPosition({0.f, 0.f});
    m_panel->addChild(m_emptyMenu, 4);

    m_emptySetChannelBtn = makePillButton(
        tx("Elegir Canal", "Set Channel"),
        {125, 62, 225}, {255, 255, 255}, {92.f, 22.f}, nullptr,
        [] { TwitchChatConfigPopup::open(); }
    );
    if (m_emptySetChannelBtn) m_emptyMenu->addChild(m_emptySetChannelBtn);
}

void TwitchChatOverlay::applyOpacity() {
    auto const bgAlpha = static_cast<GLubyte>(std::clamp(m_opacity * 238.f, 55.f, 245.f));
    auto const hdrAlpha = static_cast<GLubyte>(std::clamp(m_opacity * 248.f, 90.f, 252.f));
    auto const vpAlpha = static_cast<GLubyte>(std::clamp(m_opacity * 226.f, 40.f, 240.f));
    auto const accAlpha = static_cast<GLubyte>(std::clamp(m_opacity * 245.f, 90.f, 250.f));

    if (m_bg) m_bg->setOpacity(bgAlpha);
    if (m_headerBg) m_headerBg->setOpacity(hdrAlpha);
    if (m_viewportBg) m_viewportBg->setOpacity(vpAlpha);
    if (m_accentBar) m_accentBar->setOpacity(accAlpha);
}

void TwitchChatOverlay::rebuildLayout() {
    if (!m_panel) return;

    float const w = m_minimized ? kMiniW : (m_expanded ? kExpandedW : kCompactW);
    float const h = m_minimized ? kMiniH : (m_expanded ? kExpandedH : kCompactH);

    m_panel->setContentSize({w, h});
    if (m_bg) m_bg->setContentSize({w, h});

    float const headerY = h - kHeaderH;
    if (m_headerBg) {
        m_headerBg->setContentSize({w, kHeaderH});
        m_headerBg->setPosition({0.f, headerY});
    }
    if (m_accentBar) {
        m_accentBar->setContentSize({w, 1.5f});
        m_accentBar->setPosition({0.f, headerY});
        m_accentBar->setVisible(!m_minimized);
    }
    if (m_headerMenu) {
        m_headerMenu->setContentSize({w, h});
    }

    float const cy = headerY + kHeaderH * 0.5f;
    if (m_liveDot) m_liveDot->setPosition({9.f, cy});
    if (m_titleLabel) m_titleLabel->setPosition({16.f, cy + 0.5f});

    float rightX = w - 4.f;
    auto placeRight = [&](CCMenuItemSpriteExtra* btn, bool visible, bool enabled) {
        if (!btn) return;
        btn->setVisible(visible);
        btn->setEnabled(enabled);
        if (!visible) return;
        float const bw = btn->getContentSize().width;
        btn->setPosition({rightX - bw * 0.5f, cy});
        rightX -= (bw + 2.f);
    };

    bool const showFull = !m_minimized;
    bool const unlocked = !m_locked;

    if (m_minLabel) {
        m_minLabel->setString(m_minimized ? tx("Ver", "Show") : "_");
        m_minLabel->limitLabelWidth(12.f, 0.24f, 0.11f);
    }
    if (m_sizeLabel) {
        m_sizeLabel->setString(m_expanded ? "-" : "+");
    }
    if (m_lockLabel) {
        m_lockLabel->setString(m_locked ? "U" : "L");
        m_lockLabel->setColor(m_locked ? ccColor3B{255, 198, 92} : ccColor3B{225, 225, 240});
    }
    if (m_lockBtn) {
        if (auto* body = m_lockBtn->getNormalImage()) {
            if (auto* bg = typeinfo_cast<NineSlice*>(body->getChildByTag(10))) {
                bg->setColor(m_locked ? ccColor3B{138, 88, 22} : ccColor3B{48, 44, 68});
            }
        }
    }

    placeRight(m_closeBtn, unlocked, unlocked);
    placeRight(m_minBtn, unlocked, unlocked);
    placeRight(m_sizeBtn, showFull && unlocked, showFull && unlocked);
    placeRight(m_lockBtn, showFull, showFull);
    placeRight(m_cfgBtn, showFull && unlocked, showFull && unlocked);

    if (m_titleLabel) {
        float const titleMaxW = std::max(34.f, rightX - 24.f);
        m_titleLabel->setLimitLabelWidth(titleMaxW, 0.34f, 0.18f);
    }

    if (m_viewportBg) m_viewportBg->setVisible(showFull);
    if (m_clip) m_clip->setVisible(showFull);

    if (showFull) {
        float const viewW = std::max(40.f, w - kPad * 2.f);
        float const viewH = std::max(40.f, h - kHeaderH - kPad * 2.f);
        if (m_viewportBg) {
            m_viewportBg->setContentSize({viewW, viewH});
            m_viewportBg->setPosition({kPad, kPad});
        }
        if (m_clip) {
            m_clip->setContentSize({viewW, viewH});
            m_clip->setPosition({kPad, kPad});
            if (auto* st = m_clip->getStencil()) {
                st->setContentSize({viewW, viewH});
            }
        }
        if (m_emptyLabel) {
            m_emptyLabel->setMaxWidth(std::max(60.f, viewW - 16.f));
            m_emptyLabel->setPosition({w * 0.5f, kPad + viewH * 0.56f});
        }
        if (m_emptyMenu) {
            m_emptyMenu->setContentSize({w, h});
        }
        if (m_emptySetChannelBtn) {
            m_emptySetChannelBtn->setPosition({w * 0.5f, kPad + viewH * 0.34f});
        }
    }

    updateHeaderLabels();
    updateEmptyState();
    clampPosition();
}

void TwitchChatOverlay::updateHeaderLabels() {
    auto& service = TwitchChatService::get();
    std::string const& ch = service.activeChannel();

    if (m_titleLabel) {
        std::string title = ch.empty() ? std::string("Twitch") : ("#" + ch);
        m_titleLabel->setText(std::move(title));
    }

    if (m_countLabel) {
        size_t const viewers = service.chatterCount();
        if (service.state() == ConnectionState::Connected && viewers > 0 && !m_minimized && m_titleLabel) {
            std::string txt = fmt::format("({})", viewers);
            m_countLabel->setString(txt.c_str());
            float const txPos = m_titleLabel->getPositionX() + m_titleLabel->getScaledContentSize().width + 3.f;
            float const headerY = (m_panel ? m_panel->getContentSize().height : kCompactH) - kHeaderH;
            m_countLabel->setPosition({txPos, headerY + kHeaderH * 0.5f});
            float const limitRight = m_cfgBtn && m_cfgBtn->isVisible()
                ? (m_cfgBtn->getPositionX() - m_cfgBtn->getContentSize().width * 0.5f - 4.f)
                : (m_lockBtn ? m_lockBtn->getPositionX() - 12.f : 120.f);
            m_countLabel->setVisible(txPos + m_countLabel->getScaledContentSize().width < limitRight);
        } else {
            m_countLabel->setVisible(false);
        }
    }
}

void TwitchChatOverlay::updateEmptyState() {
    if (m_minimized) {
        if (m_emptyLabel) m_emptyLabel->setVisible(false);
        if (m_emptyMenu) m_emptyMenu->setVisible(false);
        if (m_emptySetChannelBtn) m_emptySetChannelBtn->setEnabled(false);
        return;
    }

    auto& service = TwitchChatService::get();
    bool const needsChannel = (service.state() == ConnectionState::NeedsChannel) || service.resolvedChannel().empty();
    bool const noRows = m_rows.empty();

    if (m_emptyLabel) {
        if (needsChannel) {
            m_emptyLabel->setText(tx("Sin canal configurado", "No channel configured"));
            m_emptyLabel->setVisible(true);
        } else if (noRows) {
            std::string msg = service.statusText().empty()
                ? std::string(tx("Esperando mensajes...", "Waiting for messages..."))
                : service.statusText();
            m_emptyLabel->setText(std::move(msg));
            m_emptyLabel->setVisible(true);
        } else {
            m_emptyLabel->setVisible(false);
        }
    }

    bool const showBtn = needsChannel && !m_locked;
    if (m_emptyMenu) m_emptyMenu->setVisible(showBtn);
    if (m_emptySetChannelBtn) {
        m_emptySetChannelBtn->setVisible(showBtn);
        m_emptySetChannelBtn->setEnabled(showBtn);
    }
}

void TwitchChatOverlay::tick(float dt) {
    m_pulseClock += dt;

    if (m_liveDot) {
        auto const st = TwitchChatService::get().state();
        ccColor4F col{0.55f, 0.56f, 0.64f, 0.9f};
        float pulse = 1.f;
        if (st == ConnectionState::Connected) {
            pulse = 0.68f + 0.32f * std::sin(m_pulseClock * 3.8f);
            col = {0.22f * pulse, 0.94f * pulse, 0.50f * pulse, 0.98f};
        } else if (st == ConnectionState::Connecting) {
            pulse = 0.55f + 0.45f * std::sin(m_pulseClock * 6.0f);
            col = {1.0f * pulse, 0.78f * pulse, 0.25f * pulse, 0.95f};
        } else if (st == ConnectionState::Error) {
            col = {0.98f, 0.32f, 0.36f, 0.95f};
        }
        m_liveDot->clear();
        m_liveDot->drawDot({0.f, 0.f}, 3.1f, col);
    }

    m_refreshAccum += dt;
    if (m_refreshAccum >= kRefreshEvery) {
        m_refreshAccum = 0.f;
        auto& service = TwitchChatService::get();
        uint64_t const rev = service.revision();
        if (rev != m_lastRevision) {
            bool const channelChanged = (service.activeChannel() != m_lastChannel);
            updateHeaderLabels();
            if (m_minimized) {
                m_lastRevision = rev;
                m_lastChannel = service.activeChannel();
            } else {
                // Full rebuild when revision jumped without new seq (e.g. CLEARMSG / filter toggle / channel change).
                bool const needFull = channelChanged || (service.latestSeq() < m_lastSeq)
                    || (service.latestSeq() == m_lastSeq && rev != m_lastRevision);
                refreshMessages(needFull);
            }
        }
    }
}

void TwitchChatOverlay::appendEventRows(TwitchChatEvent const& ev, size_t maxChars) {
    ccColor3B const userCol{ev.colorR, ev.colorG, ev.colorB};
    ccColor3B const bodyCol = eventBodyColor(ev);

    bool const isChatLine = (ev.kind == ChatEventKind::Message || ev.kind == ChatEventKind::Cheer);
    std::string prefix;
    if (isChatLine) {
        if (!ev.badgePrefix.empty()) {
            prefix += ev.badgePrefix;
            prefix.push_back(' ');
        }
        if (ev.isFirstMsg) {
            prefix += "[1st] ";
        }
        prefix += ev.username;
        prefix += ev.isAction ? " " : ": ";
    }

    std::string const& text = ev.text;
    if (text.empty()) return;

    size_t const prefixChars = utf8CharCount(prefix);
    size_t firstLineCap = maxChars;
    if (isChatLine && prefixChars + 6 < maxChars) {
        firstLineCap = maxChars - prefixChars;
    } else if (isChatLine && prefixChars >= maxChars) {
        // Long username gets its own line so the message body stays readable.
        m_rows.push_back({m_nextRowId++, prefix, userCol, "", bodyCol, true});
        prefix.clear();
        firstLineCap = maxChars;
    }

    size_t pos = 0;
    size_t linesAdded = 0;
    while (pos < text.size() && linesAdded < kMaxLinesPerEvent) {
        size_t const cap = (linesAdded == 0) ? firstLineCap : maxChars;
        bool skippedSpace = false;
        size_t split = findWrapSplit(text, pos, std::max<size_t>(8, cap), skippedSpace);
        if (split <= pos) {
            split = std::min(text.size(), pos + utf8SafeCut(text.substr(pos), std::max<size_t>(8, cap)));
        }

        std::string chunk = text.substr(pos, split - pos);
        if (linesAdded + 1 == kMaxLinesPerEvent && split < text.size()) {
            size_t const cut = utf8SafeCut(chunk, chunk.size() > 3 ? chunk.size() - 3 : 0);
            chunk.resize(cut);
            chunk += "...";
        }

        WrappedRow row;
        row.rowId = m_nextRowId++;
        row.prefix = (linesAdded == 0) ? prefix : std::string{};
        row.prefixColor = userCol;
        row.body = std::move(chunk);
        row.bodyColor = bodyCol;
        row.isFirstLine = (linesAdded == 0);
        m_rows.push_back(std::move(row));

        ++linesAdded;
        pos = split;
        if (skippedSpace) {
            while (pos < text.size() && text[pos] == ' ') ++pos;
        }
    }

    while (m_rows.size() > kMaxWrappedRows) {
        m_rows.pop_front();
    }
}

void TwitchChatOverlay::refreshMessages(bool fullRebuild) {
    auto& service = TwitchChatService::get();
    uint64_t const seq = service.latestSeq();
    uint64_t const rev = service.revision();
    m_lastRevision = rev;
    m_lastChannel = service.activeChannel();

    if (m_minimized || !m_clip) {
        m_lastSeq = seq;
        updateEmptyState();
        return;
    }

    float const viewW = m_clip->getContentSize().width;
    float const maxTextW = std::max(40.f, viewW - kTextPadX * 2.f);
    size_t const maxChars = std::max<size_t>(16, static_cast<size_t>(maxTextW / std::max(2.f, m_avgCharW)));

    if (fullRebuild) {
        m_rows.clear();
        for (auto& slot : m_pool) {
            slot.boundRowId = 0;
        }
        auto all = service.snapshot();
        for (auto const& ev : all) {
            appendEventRows(ev, maxChars);
        }
    } else {
        auto added = service.snapshotAfter(m_lastSeq);
        for (auto const& ev : added) {
            appendEventRows(ev, maxChars);
        }
    }

    m_lastSeq = seq;
    updateEmptyState();
    layoutVisiblePool();
}

void TwitchChatOverlay::layoutVisiblePool() {
    if (!m_clip || m_minimized) return;

    float const viewH = m_clip->getContentSize().height;
    size_t const n = m_rows.size();

    if (n == 0) {
        for (auto& slot : m_pool) {
            if (slot.prefixLabel) slot.prefixLabel->setVisible(false);
            if (slot.bodyLabel) slot.bodyLabel->setVisible(false);
        }
        return;
    }

    float const contentH = kTextPadY * 2.f + static_cast<float>(n) * m_lineH;
    float const maxScroll = std::max(0.f, contentH - viewH);
    if (m_autoScroll) {
        m_scrollFromBottom = 0.f;
    } else {
        m_scrollFromBottom = std::clamp(m_scrollFromBottom, 0.f, maxScroll);
    }

    bool const fitsViewport = (contentH <= viewH);
    size_t slotIdx = 0;

    auto bindSlot = [&](PoolSlot& slot, WrappedRow const& row, float y) {
        if (!slot.prefixLabel || !slot.bodyLabel) return;
        if (slot.boundRowId != row.rowId) {
            slot.boundRowId = row.rowId;
            if (!row.prefix.empty()) {
                slot.prefixLabel->setText(row.prefix);
                slot.prefixLabel->setColor(row.prefixColor);
                slot.prefixLabel->validate();
                slot.prefixWidth = slot.prefixLabel->getScaledContentSize().width;
            } else {
                slot.prefixLabel->setText("");
                slot.prefixWidth = 0.f;
            }
            slot.bodyLabel->setText(row.body);
            slot.bodyLabel->setColor(row.bodyColor);
        }

        if (!row.prefix.empty()) {
            slot.prefixLabel->setPosition({kTextPadX, y});
            slot.prefixLabel->setVisible(true);
            slot.bodyLabel->setPosition({kTextPadX + slot.prefixWidth, y});
        } else {
            slot.prefixLabel->setVisible(false);
            slot.bodyLabel->setPosition({kTextPadX, y});
        }
        slot.bodyLabel->setVisible(!row.body.empty());
    };

    if (fitsViewport) {
        float y = viewH - kTextPadY - m_lineH;
        for (size_t i = 0; i < n && slotIdx < m_pool.size(); ++i) {
            bindSlot(m_pool[slotIdx++], m_rows[i], y);
            y -= m_lineH;
        }
    } else {
        for (size_t i = 0; i < n && slotIdx < m_pool.size(); ++i) {
            float const y = kTextPadY + static_cast<float>(n - 1 - i) * m_lineH - m_scrollFromBottom;
            if (y < -m_lineH || y > viewH) continue;
            bindSlot(m_pool[slotIdx++], m_rows[i], y);
        }
    }

    for (; slotIdx < m_pool.size(); ++slotIdx) {
        if (m_pool[slotIdx].prefixLabel) m_pool[slotIdx].prefixLabel->setVisible(false);
        if (m_pool[slotIdx].bodyLabel) m_pool[slotIdx].bodyLabel->setVisible(false);
    }
}

void TwitchChatOverlay::scrollBy(float deltaFromBottom) {
    if (!m_clip || m_rows.empty()) return;
    float const viewH = m_clip->getContentSize().height;
    float const contentH = kTextPadY * 2.f + static_cast<float>(m_rows.size()) * m_lineH;
    float const maxScroll = std::max(0.f, contentH - viewH);
    if (maxScroll <= 0.f) return;

    m_scrollFromBottom = std::clamp(m_scrollFromBottom + deltaFromBottom, 0.f, maxScroll);
    m_autoScroll = (m_scrollFromBottom <= 0.5f);
    layoutVisiblePool();
}

void TwitchChatOverlay::clampPosition() {
    if (!m_panel) return;
    auto const win = CCDirector::get()->getWinSize();
    auto const sz = m_panel->getContentSize();
    auto pos = m_panel->getPosition();
    pos.x = std::clamp(pos.x, 4.f, std::max(4.f, win.width - sz.width - 4.f));
    pos.y = std::clamp(pos.y, 4.f, std::max(4.f, win.height - sz.height - 4.f));
    m_panel->setPosition(pos);
}

void TwitchChatOverlay::applyDefaultRightPosition() {
    if (!m_panel) return;
    auto const win = CCDirector::get()->getWinSize();
    auto const sz = m_panel->getContentSize();
    m_panel->setPosition({
        std::max(4.f, win.width - sz.width - 8.f),
        std::max(4.f, (win.height - sz.height) * 0.5f)
    });
    clampPosition();
}

void TwitchChatOverlay::loadPosition() {
    if (!m_panel) return;
    auto* mod = Mod::get();
    if (mod) {
        double const fx = mod->getSavedValue<double>(kSavedPosX, -1.0);
        double const fy = mod->getSavedValue<double>(kSavedPosY, -1.0);
        if (fx >= 0.0 && fx <= 1.0 && fy >= 0.0 && fy <= 1.0) {
            auto const win = CCDirector::get()->getWinSize();
            m_panel->setPosition({
                static_cast<float>(fx * win.width),
                static_cast<float>(fy * win.height)
            });
            clampPosition();
            return;
        }
    }
    applyDefaultRightPosition();
}

void TwitchChatOverlay::savePosition() {
    if (!m_panel) return;
    auto* dir = CCDirector::get();
    auto* mod = Mod::get();
    if (!dir || !mod) return;
    auto const win = dir->getWinSize();
    if (win.width <= 0.f || win.height <= 0.f) return;
    auto const pos = m_panel->getPosition();
    mod->setSavedValue<double>(kSavedPosX, std::clamp<double>(pos.x / win.width, 0.0, 1.0));
    mod->setSavedValue<double>(kSavedPosY, std::clamp<double>(pos.y / win.height, 0.0, 1.0));
    (void)mod->saveData();
}

bool TwitchChatOverlay::pointInsideViewport(CCPoint const& worldPos) const {
    if (!m_clip || m_minimized) return false;
    auto const local = m_clip->convertToNodeSpace(worldPos);
    auto const sz = m_clip->getContentSize();
    return local.x >= 0.f && local.y >= 0.f && local.x <= sz.width && local.y <= sz.height;
}

bool TwitchChatOverlay::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (!m_panel || !this->isVisible() || !touch || m_locked) return false;
    auto const loc = touch->getLocation();
    auto const local = m_panel->convertToNodeSpace(loc);
    auto const sz = m_panel->getContentSize();
    if (local.x < 0.f || local.y < 0.f || local.x > sz.width || local.y > sz.height) {
        return false;
    }

    if (m_minimized || local.y >= sz.height - kHeaderH) {
        m_dragMode = DragMode::Window;
        m_dragTouchStart = loc;
        m_dragPanelStart = m_panel->getPosition();
        return true;
    }

    m_dragMode = DragMode::Scroll;
    m_dragTouchStart = loc;
    m_dragScrollStart = m_scrollFromBottom;
    return true;
}

void TwitchChatOverlay::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (m_dragMode == DragMode::None || !m_panel || !touch) return;
    auto const delta = touch->getLocation() - m_dragTouchStart;
    if (m_dragMode == DragMode::Window) {
        m_panel->setPosition(m_dragPanelStart + delta);
        clampPosition();
    } else if (m_dragMode == DragMode::Scroll) {
        float const target = m_dragScrollStart - delta.y;
        scrollBy(target - m_scrollFromBottom);
    }
}

void TwitchChatOverlay::ccTouchEnded(CCTouch*, CCEvent*) {
    if (m_dragMode == DragMode::Window) {
        savePosition();
    }
    m_dragMode = DragMode::None;
}

void TwitchChatOverlay::ccTouchCancelled(CCTouch*, CCEvent*) {
    if (m_dragMode == DragMode::Window) {
        savePosition();
    }
    m_dragMode = DragMode::None;
}

} // namespace paimon::twitch_chat
