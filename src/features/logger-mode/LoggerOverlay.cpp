#include "LoggerOverlay.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/Localization.hpp"

#include <Geode/ui/OverlayManager.hpp>
#include <Geode/utils/Keyboard.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::logger {

namespace {

constexpr int kOverlayZOrder = 999200;
constexpr int kTouchPriorityPanel = -950;
constexpr int kTouchPriorityMenu = -970;

constexpr float kCompactW = 320.f;
constexpr float kCompactH = 160.f;
constexpr float kExpandedW = 470.f;
constexpr float kExpandedH = 245.f;
constexpr float kMiniW = 148.f;
constexpr float kMiniH = 22.f;

constexpr float kHeaderH = 20.f;
constexpr float kPad = 5.f;
constexpr float kTextPadX = 5.f;
constexpr float kTextPadY = 4.f;
constexpr float kTextScale = 0.42f;
constexpr float kRefreshEvery = 0.2f;

constexpr size_t kPoolSize = 32;
constexpr size_t kMaxWrappedLines = 700;
constexpr size_t kInitialLoadEntries = 200;
constexpr size_t kMaxLinesPerEntry = 5;

constexpr char const* kSavedPosX = "logger-mode-pos-x";
constexpr char const* kSavedPosY = "logger-mode-pos-y";
constexpr char const* kSavedMinimized = "logger-mode-minimized";
constexpr char const* kSavedExpanded = "logger-mode-expanded";
constexpr char const* kSavedFilter = "logger-mode-filter";

ccColor3B severityColor(Severity sev) {
    switch (sev.m_value) {
        case Severity::Trace:   return {155, 165, 185};
        case Severity::Debug:   return {115, 210, 255};
        case Severity::Info:    return {235, 240, 248};
        case Severity::Warning: return {255, 205, 85};
        case Severity::Error:   return {255, 105, 105};
        default:                return {220, 225, 235};
    }
}

char const* severityTag(Severity sev) {
    switch (sev.m_value) {
        case Severity::Trace:   return "TRC";
        case Severity::Debug:   return "DBG";
        case Severity::Info:    return "INF";
        case Severity::Warning: return "WRN";
        case Severity::Error:   return "ERR";
        default:                return "LOG";
    }
}

char const* filterText(LogFilter f) {
    switch (f) {
        case LogFilter::All:        return "ALL";
        case LogFilter::Paimbnails: return "PAIM";
        case LogFilter::WarnPlus:   return "WARN";
        case LogFilter::ErrorOnly:  return "ERR";
    }
    return "ALL";
}

std::string sanitizeForBMFont(std::string const& raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 420));
    for (unsigned char ch : raw) {
        if (out.size() >= 417) {
            out += "...";
            break;
        }
        if (ch == '\n' || ch == '\r' || ch == '\t') {
            out.push_back(' ');
        } else if (ch >= 32 && ch < 127) {
            out.push_back(static_cast<char>(ch));
        } else if (ch >= 128) {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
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
        lbl->limitLabelWidth(std::max(8.f, size.width - 5.f), 0.25f, 0.12f);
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

} // namespace

LoggerOverlay* LoggerOverlay::s_instance = nullptr;

LoggerOverlay* LoggerOverlay::get() {
    return s_instance;
}

void LoggerOverlay::show() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (s_instance && s_instance->getParent()) {
        s_instance->setVisible(true);
        s_instance->refreshLogs(true);
        return;
    }

    auto* ov = new LoggerOverlay();
    if (!ov->init()) {
        CC_SAFE_DELETE(ov);
        return;
    }
    ov->autorelease();

    if (auto* host = OverlayManager::get()) {
        host->addChild(ov, kOverlayZOrder);
    } else if (auto* scene = CCDirector::get()->getRunningScene()) {
        scene->addChild(ov, 99999);
    }
}

void LoggerOverlay::hide() {
    if (!s_instance) return;
    auto* inst = s_instance;
    s_instance = nullptr;
    inst->m_wheelListener.destroy();
    inst->unscheduleAllSelectors();
    if (inst->getParent()) {
        inst->removeFromParent();
    }
}

bool LoggerOverlay::init() {
    if (!CCLayer::init()) return false;
    s_instance = this;
    setID("logger-mode-overlay"_spr);

    auto const win = CCDirector::get()->getWinSize();
    this->setContentSize(win);
    this->setTouchEnabled(true);

    if (auto* mod = Mod::get()) {
        m_minimized = mod->getSavedValue<bool>(kSavedMinimized, false);
        m_expanded = mod->getSavedValue<bool>(kSavedExpanded, false);
        int rawFilter = static_cast<int>(mod->getSavedValue<int64_t>(kSavedFilter, 0));
        if (rawFilter < 0 || rawFilter > 3) rawFilter = 0;
        m_filter = static_cast<LogFilter>(rawFilter);
    }

    buildUI();
    loadPosition();
    rebuildLayout();
    refreshLogs(true);

    m_wheelListener = ScrollWheelEvent().listen([this](double, double yoff) {
        if (!this->isVisible() || m_minimized || yoff == 0.0) return false;
        if (!pointInsideViewport(geode::cocos::getMousePos())) return false;
        scrollBy(static_cast<float>(yoff) * (m_lineH * 2.5f));
        return true;
    });

    this->schedule(schedule_selector(LoggerOverlay::tick));
    return true;
}

void LoggerOverlay::onEnter() {
    CCLayer::onEnter();
    if (m_priorityScheduled) return;
    m_priorityScheduled = true;
    WeakRef<LoggerOverlay> weak = this;
    Loader::get()->queueInMainThread([weak] {
        auto self = weak.lock();
        if (!self || !self->getParent()) return;
        if (self->m_headerMenu) self->m_headerMenu->setHandlerPriority(kTouchPriorityMenu);
    });
}

void LoggerOverlay::onExit() {
    m_wheelListener.destroy();
    if (auto* dir = CCDirector::get()) {
        if (auto* td = dir->getTouchDispatcher()) {
            td->removeDelegate(this);
        }
    }
    if (s_instance == this) s_instance = nullptr;
    CCLayer::onExit();
}

void LoggerOverlay::registerWithTouchDispatcher() {
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, kTouchPriorityPanel, true);
}

void LoggerOverlay::buildUI() {
    if (auto* probe = CCLabelBMFont::create(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789[]():-_ ",
            "chatFont.fnt")) {
        float const w = probe->getContentSize().width * kTextScale;
        if (w > 10.f) m_avgCharW = (w / 70.f) * 1.05f;
        float const h = probe->getContentSize().height * kTextScale;
        if (h > 4.f) m_lineH = std::max(9.5f, h + 1.f);
    }

    m_panel = CCNode::create();
    m_panel->setAnchorPoint({0.f, 0.f});
    m_panel->ignoreAnchorPointForPosition(false);
    this->addChild(m_panel, 1);

    m_bg = NineSlice::create("square02b_001.png");
    if (m_bg) {
        m_bg->setScaleMultiplier(0.38f);
        m_bg->setColor({12, 16, 24});
        m_bg->setOpacity(232);
        m_bg->setAnchorPoint({0.f, 0.f});
        m_bg->setPosition({0.f, 0.f});
        m_panel->addChild(m_bg, 0);
    }

    m_headerBg = NineSlice::create("square02b_001.png");
    if (m_headerBg) {
        m_headerBg->setScaleMultiplier(0.32f);
        m_headerBg->setColor({22, 29, 44});
        m_headerBg->setOpacity(245);
        m_headerBg->setAnchorPoint({0.f, 0.f});
        m_panel->addChild(m_headerBg, 1);
    }

    m_viewportBg = NineSlice::create("square02b_001.png");
    if (m_viewportBg) {
        m_viewportBg->setScaleMultiplier(0.32f);
        m_viewportBg->setColor({7, 10, 16});
        m_viewportBg->setOpacity(235);
        m_viewportBg->setAnchorPoint({0.f, 0.f});
        m_panel->addChild(m_viewportBg, 1);
    }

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
            auto* lbl = CCLabelBMFont::create("", "chatFont.fnt");
            if (!lbl) continue;
            lbl->setScale(kTextScale);
            lbl->setAnchorPoint({0.f, 0.f});
            lbl->setVisible(false);
            m_clip->addChild(lbl, 1);
            m_pool.push_back({lbl, 0});
        }
    }

    m_liveDot = CCDrawNode::create();
    m_panel->addChild(m_liveDot, 3);

    m_titleLabel = CCLabelBMFont::create("LOG", "goldFont.fnt");
    if (m_titleLabel) {
        m_titleLabel->setScale(0.38f);
        m_titleLabel->setAnchorPoint({0.f, 0.5f});
        m_panel->addChild(m_titleLabel, 3);
    }

    m_countLabel = CCLabelBMFont::create("0", "chatFont.fnt");
    if (m_countLabel) {
        m_countLabel->setScale(0.45f);
        m_countLabel->setColor({180, 200, 225});
        m_countLabel->setAnchorPoint({0.f, 0.5f});
        m_panel->addChild(m_countLabel, 3);
    }

    m_headerMenu = CCMenu::create();
    m_headerMenu->setPosition({0.f, 0.f});
    m_panel->addChild(m_headerMenu, 4);

    m_filterBtn = makePillButton(
        filterText(m_filter), {36, 52, 82}, {150, 215, 255}, {28.f, 13.f}, &m_filterLabel,
        [this] {
            int next = (static_cast<int>(m_filter) + 1) % 4;
            m_filter = static_cast<LogFilter>(next);
            if (auto* mod = Mod::get()) {
                mod->setSavedValue<int64_t>(kSavedFilter, next);
            }
            if (m_filterLabel) {
                m_filterLabel->setString(filterText(m_filter));
                m_filterLabel->limitLabelWidth(23.f, 0.25f, 0.12f);
            }
            m_autoScroll = true;
            m_scrollFromBottom = 0.f;
            refreshLogs(true);
        }
    );
    if (m_filterBtn) m_headerMenu->addChild(m_filterBtn);

    m_autoBtn = makePillButton(
        "Auto", {28, 72, 48}, {135, 250, 165}, {26.f, 13.f}, &m_autoLabel,
        [this] {
            m_autoScroll = !m_autoScroll;
            if (m_autoScroll) m_scrollFromBottom = 0.f;
            updateStatusLabels();
            layoutVisiblePool();
        }
    );
    if (m_autoBtn) m_headerMenu->addChild(m_autoBtn);

    m_copyBtn = makePillButton(
        "Copy", {44, 52, 68}, {230, 235, 245}, {25.f, 13.f}, nullptr,
        [this] {
            auto text = LoggerModeService::get().formatForClipboard(m_filter);
            if (!text.empty()) {
                geode::utils::clipboard::write(text);
                m_copyFlashTimer = 1.6f;
                updateStatusLabels();
            }
        }
    );
    if (m_copyBtn) m_headerMenu->addChild(m_copyBtn);

    m_clearBtn = makePillButton(
        "Clr", {62, 42, 46}, {255, 185, 185}, {21.f, 13.f}, nullptr,
        [this] {
            LoggerModeService::get().clear();
            m_autoScroll = true;
            m_scrollFromBottom = 0.f;
            refreshLogs(true);
        }
    );
    if (m_clearBtn) m_headerMenu->addChild(m_clearBtn);

    m_sizeBtn = makePillButton(
        m_expanded ? "-" : "+", {44, 52, 68}, {230, 235, 245}, {14.f, 13.f}, &m_sizeLabel,
        [this] {
            m_expanded = !m_expanded;
            if (auto* mod = Mod::get()) {
                mod->setSavedValue<bool>(kSavedExpanded, m_expanded);
            }
            rebuildLayout();
            refreshLogs(true);
        }
    );
    if (m_sizeBtn) m_headerMenu->addChild(m_sizeBtn);

    m_minBtn = makePillButton(
        m_minimized ? paimon::loc::tx("Ver", "Show") : "_", {44, 52, 68}, {255, 225, 135}, {18.f, 13.f}, &m_minLabel,
        [this] {
            m_minimized = !m_minimized;
            if (auto* mod = Mod::get()) {
                mod->setSavedValue<bool>(kSavedMinimized, m_minimized);
            }
            rebuildLayout();
            if (!m_minimized) refreshLogs(true);
        }
    );
    if (m_minBtn) m_headerMenu->addChild(m_minBtn);

    m_closeBtn = makePillButton(
        "X", {115, 36, 42}, {255, 220, 220}, {14.f, 13.f}, nullptr,
        [] {
            LoggerModeService::get().setActive(false);
        }
    );
    if (m_closeBtn) m_headerMenu->addChild(m_closeBtn);

    m_emptyLabel = CCLabelBMFont::create(paimon::loc::tx("Sin logs para este filtro...", "No logs for this filter..."), "chatFont.fnt");
    if (m_emptyLabel) {
        m_emptyLabel->setScale(0.46f);
        m_emptyLabel->setColor({140, 150, 170});
        m_panel->addChild(m_emptyLabel, 3);
    }
}

void LoggerOverlay::rebuildLayout() {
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
    if (m_headerMenu) {
        m_headerMenu->setContentSize({w, h});
    }

    float const cy = headerY + kHeaderH * 0.5f;
    if (m_liveDot) m_liveDot->setPosition({9.f, cy});
    if (m_titleLabel) m_titleLabel->setPosition({16.f, cy + 1.f});
    if (m_countLabel) m_countLabel->setPosition({44.f, cy + 0.5f});

    float rightX = w - 4.f;
    auto placeRight = [&](CCMenuItemSpriteExtra* btn) {
        if (!btn) return;
        float bw = btn->getContentSize().width;
        btn->setPosition({rightX - bw * 0.5f, cy});
        rightX -= (bw + 2.5f);
    };

    placeRight(m_closeBtn);
    placeRight(m_minBtn);

    if (m_minLabel) {
        m_minLabel->setString(m_minimized ? paimon::loc::tx("Ver", "Show") : "_");
        m_minLabel->limitLabelWidth(14.f, 0.25f, 0.12f);
    }
    if (m_sizeLabel) {
        m_sizeLabel->setString(m_expanded ? "-" : "+");
    }

    bool const showFull = !m_minimized;
    for (auto* btn : {m_sizeBtn, m_clearBtn, m_copyBtn, m_autoBtn, m_filterBtn}) {
        if (btn) btn->setVisible(showFull);
    }
    if (showFull) {
        placeRight(m_sizeBtn);
        placeRight(m_clearBtn);
        placeRight(m_copyBtn);
        placeRight(m_autoBtn);
        placeRight(m_filterBtn);
    }

    if (m_viewportBg) m_viewportBg->setVisible(showFull);
    if (m_clip) m_clip->setVisible(showFull);
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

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
            m_emptyLabel->setPosition({w * 0.5f, kPad + viewH * 0.5f});
        }
    }

    updateStatusLabels();
    clampPosition();
}

void LoggerOverlay::updateStatusLabels() {
    size_t total = 0;
    size_t warns = 0;
    size_t errs = 0;
    LoggerModeService::get().counts(total, warns, errs);

    if (m_countLabel) {
        if (m_copyFlashTimer > 0.f) {
            m_countLabel->setString(paimon::loc::tx("Copiado!", "Copied!"));
            m_countLabel->setColor({120, 245, 160});
        } else {
            std::string txt;
            if (m_minimized && (errs > 0 || warns > 0)) {
                txt = fmt::format("{} E:{}", total, errs);
            } else {
                txt = fmt::format("{}", total);
            }
            m_countLabel->setString(txt.c_str());
            m_countLabel->setColor(errs > 0 ? ccColor3B{255, 145, 145} : ccColor3B{180, 200, 225});
        }
    }

    if (m_autoLabel) {
        m_autoLabel->setColor(m_autoScroll ? ccColor3B{135, 250, 165} : ccColor3B{150, 160, 175});
    }
}

void LoggerOverlay::tick(float dt) {
    m_pulseClock += dt;
    if (m_copyFlashTimer > 0.f) {
        m_copyFlashTimer = std::max(0.f, m_copyFlashTimer - dt);
        if (m_copyFlashTimer == 0.f) updateStatusLabels();
    }

    if (m_liveDot) {
        float const pulse = 0.65f + 0.35f * std::sin(m_pulseClock * 4.2f);
        m_liveDot->clear();
        m_liveDot->drawDot({0.f, 0.f}, 3.2f, {0.22f * pulse, 0.94f * pulse, 0.45f * pulse, pulse});
    }

    m_refreshAccum += dt;
    if (m_refreshAccum >= kRefreshEvery) {
        m_refreshAccum = 0.f;
        uint64_t const seq = LoggerModeService::get().latestSeq();
        if (seq != m_lastSeq) {
            if (m_minimized) {
                m_lastSeq = seq;
                updateStatusLabels();
            } else {
                refreshLogs(false);
            }
        }
    }
}

void LoggerOverlay::appendEntryLines(LogEntry const& entry, size_t maxChars) {
    std::string full = fmt::format(
        "[{}] {} [{}] {}",
        entry.timeStr,
        severityTag(entry.severity),
        entry.source.empty() ? "Game" : entry.source,
        sanitizeForBMFont(entry.message)
    );
    ccColor3B const color = severityColor(entry.severity);

    size_t pos = 0;
    size_t linesAdded = 0;
    size_t const len = full.size();
    while (pos < len && linesAdded < kMaxLinesPerEntry) {
        size_t const rem = len - pos;
        if (rem <= maxChars) {
            m_lines.push_back({m_nextLineId++, full.substr(pos), color});
            break;
        }
        size_t split = pos + maxChars;
        size_t space = full.rfind(' ', split);
        if (space != std::string::npos && space > pos + maxChars / 3) {
            split = space;
        }
        std::string chunk = full.substr(pos, split - pos);
        if (linesAdded + 1 == kMaxLinesPerEntry && split < len) {
            if (chunk.size() > 3) chunk.replace(chunk.size() - 3, 3, "...");
        }
        m_lines.push_back({m_nextLineId++, std::move(chunk), color});
        ++linesAdded;
        pos = split;
        while (pos < len && full[pos] == ' ') ++pos;
    }

    while (m_lines.size() > kMaxWrappedLines) {
        m_lines.pop_front();
    }
}

void LoggerOverlay::refreshLogs(bool fullRebuild) {
    uint64_t const seq = LoggerModeService::get().latestSeq();
    if (!fullRebuild && seq == m_lastSeq) return;

    if (m_minimized || !m_clip) {
        m_lastSeq = seq;
        updateStatusLabels();
        return;
    }

    float const viewW = m_clip->getContentSize().width;
    float const maxTextW = std::max(40.f, viewW - kTextPadX * 2.f);
    size_t const maxChars = std::max<size_t>(18, static_cast<size_t>(maxTextW / std::max(2.f, m_avgCharW)));

    if (fullRebuild) {
        m_lines.clear();
        for (auto& slot : m_pool) {
            slot.boundLineId = 0;
        }
        auto rows = LoggerModeService::get().snapshotFiltered(m_filter, kInitialLoadEntries);
        for (auto const& e : rows) {
            appendEntryLines(e, maxChars);
        }
    } else {
        auto added = LoggerModeService::get().snapshotAfter(m_filter, m_lastSeq, 120);
        for (auto const& e : added) {
            appendEntryLines(e, maxChars);
        }
    }

    m_lastSeq = seq;
    updateStatusLabels();
    layoutVisiblePool();
}

void LoggerOverlay::layoutVisiblePool() {
    if (!m_clip || m_minimized) return;

    float const viewH = m_clip->getContentSize().height;
    size_t const n = m_lines.size();

    if (n == 0) {
        for (auto& slot : m_pool) {
            if (slot.label) slot.label->setVisible(false);
        }
        if (m_emptyLabel) m_emptyLabel->setVisible(true);
        return;
    }
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    float const contentH = kTextPadY * 2.f + static_cast<float>(n) * m_lineH;
    float const maxScroll = std::max(0.f, contentH - viewH);
    if (m_autoScroll) {
        m_scrollFromBottom = 0.f;
    } else {
        m_scrollFromBottom = std::clamp(m_scrollFromBottom, 0.f, maxScroll);
    }

    bool const fitsViewport = (contentH <= viewH);
    size_t slotIdx = 0;

    if (fitsViewport) {
        float y = viewH - kTextPadY - m_lineH;
        for (size_t i = 0; i < n && slotIdx < m_pool.size(); ++i) {
            auto const& line = m_lines[i];
            auto& slot = m_pool[slotIdx++];
            if (!slot.label) continue;
            if (slot.boundLineId != line.lineId) {
                slot.boundLineId = line.lineId;
                slot.label->setString(line.text.c_str());
                slot.label->setColor(line.color);
            }
            slot.label->setPosition({kTextPadX, y});
            slot.label->setVisible(true);
            y -= m_lineH;
        }
    } else {
        for (size_t i = 0; i < n && slotIdx < m_pool.size(); ++i) {
            float const y = kTextPadY + static_cast<float>(n - 1 - i) * m_lineH - m_scrollFromBottom;
            if (y < -m_lineH || y > viewH) continue;
            auto const& line = m_lines[i];
            auto& slot = m_pool[slotIdx++];
            if (!slot.label) continue;
            if (slot.boundLineId != line.lineId) {
                slot.boundLineId = line.lineId;
                slot.label->setString(line.text.c_str());
                slot.label->setColor(line.color);
            }
            slot.label->setPosition({kTextPadX, y});
            slot.label->setVisible(true);
        }
    }

    for (; slotIdx < m_pool.size(); ++slotIdx) {
        if (m_pool[slotIdx].label) m_pool[slotIdx].label->setVisible(false);
    }
}

void LoggerOverlay::scrollBy(float deltaFromBottom) {
    if (!m_clip || m_lines.empty()) return;
    float const viewH = m_clip->getContentSize().height;
    float const contentH = kTextPadY * 2.f + static_cast<float>(m_lines.size()) * m_lineH;
    float const maxScroll = std::max(0.f, contentH - viewH);
    if (maxScroll <= 0.f) return;

    m_scrollFromBottom = std::clamp(m_scrollFromBottom + deltaFromBottom, 0.f, maxScroll);
    m_autoScroll = (m_scrollFromBottom <= 0.5f);
    updateStatusLabels();
    layoutVisiblePool();
}

void LoggerOverlay::clampPosition() {
    if (!m_panel) return;
    auto const win = CCDirector::get()->getWinSize();
    auto const sz = m_panel->getContentSize();
    auto pos = m_panel->getPosition();
    pos.x = std::clamp(pos.x, 4.f, std::max(4.f, win.width - sz.width - 4.f));
    pos.y = std::clamp(pos.y, 4.f, std::max(4.f, win.height - sz.height - 4.f));
    m_panel->setPosition(pos);
}

void LoggerOverlay::loadPosition() {
    if (!m_panel) return;
    auto* mod = Mod::get();
    if (mod && mod->hasSavedValue(kSavedPosX) && mod->hasSavedValue(kSavedPosY)) {
        m_panel->setPosition({
            static_cast<float>(mod->getSavedValue<double>(kSavedPosX, 10.0)),
            static_cast<float>(mod->getSavedValue<double>(kSavedPosY, 10.0))
        });
    } else {
        m_panel->setPosition({10.f, 10.f});
    }
    clampPosition();
}

void LoggerOverlay::savePosition() {
    if (!m_panel) return;
    if (auto* mod = Mod::get()) {
        auto const pos = m_panel->getPosition();
        mod->setSavedValue<double>(kSavedPosX, pos.x);
        mod->setSavedValue<double>(kSavedPosY, pos.y);
    }
}

bool LoggerOverlay::pointInsideViewport(CCPoint const& worldPos) const {
    if (!m_clip || m_minimized) return false;
    auto const local = m_clip->convertToNodeSpace(worldPos);
    auto const sz = m_clip->getContentSize();
    return local.x >= 0.f && local.y >= 0.f && local.x <= sz.width && local.y <= sz.height;
}

bool LoggerOverlay::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (!m_panel || !this->isVisible() || !touch) return false;
    auto const loc = touch->getLocation();
    auto const local = m_panel->convertToNodeSpace(loc);
    auto const sz = m_panel->getContentSize();
    if (local.x < 0.f || local.y < 0.f || local.x > sz.width || local.y > sz.height) {
        return false;
    }

    if (local.y >= sz.height - kHeaderH) {
        m_dragMode = DragMode::Window;
        m_dragTouchStart = loc;
        m_dragPanelStart = m_panel->getPosition();
        return true;
    }

    if (!m_minimized) {
        m_dragMode = DragMode::Scroll;
        m_dragTouchStart = loc;
        m_dragScrollStart = m_scrollFromBottom;
        return true;
    }
    return false;
}

void LoggerOverlay::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (m_dragMode == DragMode::None || !m_panel || !touch) return;
    auto const delta = touch->getLocation() - m_dragTouchStart;
    if (m_dragMode == DragMode::Window) {
        m_panel->setPosition(m_dragPanelStart + delta);
        clampPosition();
    } else if (m_dragMode == DragMode::Scroll) {
        // Dragging finger/mouse up moves content up -> scrolls down toward newer logs.
        float const target = m_dragScrollStart - delta.y;
        scrollBy(target - m_scrollFromBottom);
    }
}

void LoggerOverlay::ccTouchEnded(CCTouch*, CCEvent*) {
    if (m_dragMode == DragMode::Window) {
        savePosition();
    }
    m_dragMode = DragMode::None;
}

void LoggerOverlay::ccTouchCancelled(CCTouch*, CCEvent*) {
    if (m_dragMode == DragMode::Window) {
        savePosition();
    }
    m_dragMode = DragMode::None;
}

} // namespace paimon::logger
