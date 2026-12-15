#include "CompatModsPendingPopup.hpp"
#include "ModlyModPopup.hpp"
#include "ModlyUIHelpers.hpp"
#include "../services/ModlyRepo.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::compat_mods {

namespace {
    constexpr float kPopupW   = 460.f;
    constexpr float kPopupH   = 300.f;
    constexpr float kListW    = 384.f;
    constexpr float kListH    = 141.f;
    constexpr float kListY    = 41.f;
    constexpr float kLeftX    = (kPopupW - kListW) * 0.5f; // 38.f
    constexpr float kSummaryH = 38.f;
    constexpr float kSummaryY = 223.f;
    constexpr float kToolbarY = 203.f;
    constexpr float kFooterY  = 22.f;
    constexpr float kRowH     = 47.f;

    constexpr ccColor4B kListColor {191, 114, 62, 255};
    constexpr ccColor4B kRowDark   {161, 88, 44, 255};
    constexpr ccColor4B kRowLight  {194, 114, 62, 255};
    constexpr ccColor4B kRowLine   {0, 0, 0, 55};
    constexpr ccColor3B kCPColor   {95, 230, 255};

    class ViewportClippedMenu : public CCMenu {
    public:
        static ViewportClippedMenu* create(CCNode* viewport) {
            auto* ret = new ViewportClippedMenu();
            if (ret && ret->init()) {
                ret->m_viewport = viewport;
                ret->setPosition({0.f, 0.f});
                ret->autorelease();
                return ret;
            }
            CC_SAFE_DELETE(ret);
            return nullptr;
        }

        bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
            if (!touch) return false;
            if (auto vp = m_viewport.lock()) {
                for (CCNode* n = vp.data(); n != nullptr; n = n->getParent()) {
                    if (!n->isVisible()) return false;
                }
                auto const pt = touch->getLocation();
                auto const sz = vp->getContentSize();
                auto const bl = vp->convertToWorldSpace({0.f, 0.f});
                auto const tr = vp->convertToWorldSpace({sz.width, sz.height});
                float const minX = std::min(bl.x, tr.x);
                float const maxX = std::max(bl.x, tr.x);
                float const minY = std::min(bl.y, tr.y);
                float const maxY = std::max(bl.y, tr.y);
                if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                    return false;
                }
            }
            return CCMenu::ccTouchBegan(touch, event);
        }

    private:
        WeakRef<CCNode> m_viewport;
    };
} // namespace

CompatModsPendingPopup* CompatModsPendingPopup::create(geode::CopyableFunction<void()> onChanged) {
    auto ret = new CompatModsPendingPopup();
    if (ret && ret->init(std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CompatModsPendingPopup::init(geode::CopyableFunction<void()> onChanged) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("compat-mods-pending-popup"_spr);

    m_onChanged = std::move(onChanged);
    auto& loc = Localization::get();
    this->setTitle(loc.getString("compat.pending.title").c_str(), "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        loc.getString("compat.pending.title"),
        loc.getString("compat.pending.info_body"));

    // Zone 1 — Summary Inset
    auto* summary = paimon::ui::makeInset({kListW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    m_mainLayer->addChild(summary, 2);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("gj_folderBtn_001.png")) {
        float h = std::max(1.f, icon->getContentSize().height);
        icon->setScale(18.f / h);
        icon->setPosition({20.f, kSummaryH * 0.5f});
        summary->addChild(icon, 1);
    }

    m_countLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    m_countLabel->setScale(0.42f);
    m_countLabel->setAnchorPoint({1.f, 0.5f});
    m_countLabel->setColor(kCPColor);
    m_countLabel->setPosition({kListW - 10.f, kSummaryH * 0.5f});
    summary->addChild(m_countLabel, 1);

    float leftMaxW = std::max(40.f, (kListW - 50.f) - 42.f);
    auto* sumTitle = CCLabelBMFont::create(loc.getString("compat.pending.title").c_str(), "bigFont.fnt");
    sumTitle->setScale(0.44f);
    sumTitle->setAnchorPoint({0.f, 0.5f});
    sumTitle->setColor(kCPColor);
    sumTitle->setPosition({40.f, 25.f});
    paimon::ui::shrinkLabelToFit(sumTitle, leftMaxW);
    summary->addChild(sumTitle, 1);

    auto* sumSub = CCLabelBMFont::create(loc.getString("compat.pending.subtitle").c_str(), "goldFont.fnt");
    sumSub->setScale(0.38f);
    sumSub->setAnchorPoint({0.f, 0.5f});
    sumSub->setPosition({40.f, 11.f});
    paimon::ui::shrinkLabelToFit(sumSub, leftMaxW);
    summary->addChild(sumSub, 1);

    // Zone 2 — Flush Toolbar (spanning [kLeftX, kLeftX + kListW] = 384pt)
    auto* toolbar = paimon::ui::makeZeroMenu("pending-toolbar"_spr);
    m_mainLayer->addChild(toolbar, 6);

    constexpr float kSearchW = 160.f;
    constexpr float kInputScale = 0.75f;
    m_searchInput = TextInput::create(kSearchW / kInputScale, loc.getString("community.search"), "bigFont.fnt");
    m_searchInput->setScale(kInputScale);
    m_searchInput->setMaxCharCount(40);
    m_searchInput->setCommonFilter(CommonFilter::Text);
    m_searchInput->setPosition({kLeftX + kSearchW * 0.5f, kToolbarY});
    m_searchInput->setCallback(paimon::ui::safeTextInputCallback<CompatModsPendingPopup>(
        this, &CompatModsPendingPopup::onSearchChanged));
    m_mainLayer->addChild(m_searchInput, 6);

    float curX = kLeftX + kSearchW + 5.f;
    m_refreshBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.58f, [this]() { fetchQueue(); });
    m_refreshBtn->setPosition({curX + 11.f, kToolbarY});
    toolbar->addChild(m_refreshBtn);
    curX += 22.f + 8.f;

    float remW = (kLeftX + kListW) - curX;
    float pillGap = 6.f;
    float pillW = (remW - pillGap * 2.f) / 3.f;
    auto makeFilterBtn = [&](std::string const& text, StatusFilter f, float x) {
        auto* btn = paimon::ui::makeButton(text.c_str(), [this, f]() {
            m_filter = f;
            applyFilterButtons();
            WeakRef<CompatModsPendingPopup> self = this;
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildList();
            });
        }, paimon::ui::Btn::Gray, pillW, 0.55f, "goldFont.fnt");
        btn->setPosition({x + pillW * 0.5f, kToolbarY});
        toolbar->addChild(btn);
        return btn;
    };
    m_allBtn  = makeFilterBtn(loc.getString("compat.pending.all"),     StatusFilter::All,     curX);
    m_pendBtn = makeFilterBtn(loc.getString("compat.pending.pending"), StatusFilter::Pending, curX + pillW + pillGap);
    m_chgBtn  = makeFilterBtn(loc.getString("compat.pending.changes"), StatusFilter::Changes, curX + (pillW + pillGap) * 2.f);
    applyFilterButtons();

    // Zone 3 — Main Content Well
    auto* wellBg = CCLayerColor::create(kListColor, kListW, kListH);
    wellBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(wellBg, 2);

    m_viewportNode = CCNode::create();
    m_viewportNode->setContentSize({kListW, kListH});
    m_viewportNode->setAnchorPoint({0.f, 0.f});
    m_viewportNode->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_viewportNode, 3);

    m_scroll = ScrollLayer::create({kListW, kListH});
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({0.f, 0.f});
    m_viewportNode->addChild(m_scroll, 1);

    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(borders, 5);
    }

    if (auto* bar = Scrollbar::create(m_scroll)) {
        bar->setContentSize({8.f, kListH - 8.f});
        bar->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(bar, 6);
    }

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setScale(0.4f);
    m_emptyLabel->setPosition({kPopupW * 0.5f, kListY + kListH * 0.5f});
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    m_spinner = LoadingSpinner::create(30.f);
    m_spinner->setPosition({kPopupW * 0.5f, kListY + kListH * 0.5f});
    m_spinner->setVisible(false);
    m_mainLayer->addChild(m_spinner, 8);

    // Zone 4 — Footer
    m_footerLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerLabel->setScale(0.45f);
    m_footerLabel->setAnchorPoint({0.f, 0.5f});
    m_footerLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_footerLabel, 6);

    auto* footerMenu = paimon::ui::makeZeroMenu("pending-footer"_spr);
    m_mainLayer->addChild(footerMenu, 6);

    auto* webBtn = paimon::ui::makeButton(
        loc.getString("compat.pending.web_queue").c_str(),
        []() { geode::utils::web::openLinkInBrowser("https://flozwer.org/Paimbnails/mods#review"); },
        paimon::ui::Btn::Cyan, 92.f, 0.6f, "goldFont.fnt");
    auto* closeBtn = paimon::ui::makeButton(
        loc.getString("general.cancel").c_str(),
        [this]() { this->onClose(nullptr); },
        paimon::ui::Btn::Gray, 80.f, 0.6f, "goldFont.fnt");
    footerMenu->addChild(webBtn);
    footerMenu->addChild(closeBtn);
    paimon::ui::layoutButtonRow(
        {webBtn, closeBtn}, kLeftX + 160.f, kLeftX + kListW, kFooterY, 6.f, paimon::ui::RowAlign::Right);

    fetchQueue();
    return true;
}

void CompatModsPendingPopup::onClose(CCObject* sender) {
    if (m_searchInput) m_search = m_searchInput->getString();
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void CompatModsPendingPopup::applyFilterButtons() {
    paimon::ui::setButtonSkin(m_allBtn,  m_filter == StatusFilter::All     ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
    paimon::ui::setButtonSkin(m_pendBtn, m_filter == StatusFilter::Pending ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
    paimon::ui::setButtonSkin(m_chgBtn,  m_filter == StatusFilter::Changes ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
}

void CompatModsPendingPopup::setBusy(bool busy) {
    m_loading = busy;
    if (m_spinner) m_spinner->setVisible(busy);
    if (m_emptyLabel && busy) m_emptyLabel->setVisible(false);
}

void CompatModsPendingPopup::fetchQueue() {
    setBusy(true);
    m_loadFailed = false;
    m_errorMsg.clear();

    WeakRef<CompatModsPendingPopup> self = this;
    ModlyRepo::get().fetchPending([self](bool ok, std::vector<ModlyMod> const& mods, std::string const& error) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        popup->setBusy(false);
        popup->m_loadFailed = !ok;
        popup->m_errorMsg = error;
        popup->m_pending = ok ? mods : std::vector<ModlyMod>{};
        popup->rebuildList();
    });
}

void CompatModsPendingPopup::onSearchChanged(std::string const& text) {
    std::string next = geode::utils::string::toLower(text);
    if (next == m_search) return;
    m_search = std::move(next);
    rebuildList();
}

void CompatModsPendingPopup::updateSummaryAndFooter(int visibleCount) {
    auto& loc = Localization::get();
    if (m_countLabel) {
        m_countLabel->setString(std::to_string(m_pending.size()).c_str());
        m_countLabel->setOpacity(m_pending.empty() ? 155 : 255);
    }
    if (m_footerLabel) {
        std::string txt = m_loadFailed
            ? (m_errorMsg.empty() ? loc.getString("community.error") : m_errorMsg)
            : fmt::format("{} {}", visibleCount, loc.getString("community.unit_compat"));
        m_footerLabel->setString(txt.c_str());
        m_footerLabel->setScale(0.45f);
        paimon::ui::shrinkLabelToFit(m_footerLabel, 190.f);
    }
}

void CompatModsPendingPopup::rebuildList() {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    auto& loc = Localization::get();
    auto& repo = ModlyRepo::get();

    std::vector<int> visible;
    for (int i = 0; i < static_cast<int>(m_pending.size()); ++i) {
        auto const& m = m_pending[i];
        if (m_filter == StatusFilter::Pending && m.status != "pending") continue;
        if (m_filter == StatusFilter::Changes && m.status != "changes_requested") continue;
        if (!m_search.empty()) {
            std::string hay = geode::utils::string::toLower(fmt::format("{} {} {}", m.name, m.geodeId, m.authorName));
            if (hay.find(m_search) == std::string::npos) continue;
        }
        visible.push_back(i);
    }

    updateSummaryAndFooter(static_cast<int>(visible.size()));

    if (visible.empty()) {
        content->setContentSize({kListW, kListH});
        content->setPositionY(0.f);
        if (m_emptyLabel) {
            std::string msg = m_loadFailed
                ? (m_errorMsg.empty() ? loc.getString("community.error") : m_errorMsg)
                : loc.getString("compat.pending.empty");
            m_emptyLabel->setString(msg.c_str());
            m_emptyLabel->setScale(0.4f);
            paimon::ui::shrinkLabelToFit(m_emptyLabel, kListW - 30.f);
            m_emptyLabel->setVisible(!m_loading);
        }
        return;
    }
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    float totalH = std::max(kListH, kRowH * static_cast<float>(visible.size()));
    content->setContentSize({kListW, totalH});

    for (size_t rowIdx = 0; rowIdx < visible.size(); ++rowIdx) {
        int idx = visible[rowIdx];
        auto const& mod = m_pending[idx];
        float rowY = totalH - static_cast<float>(rowIdx + 1) * kRowH;

        auto* row = CCLayerColor::create(rowIdx % 2 == 0 ? kRowDark : kRowLight, kListW, kRowH);
        row->setPosition({0.f, rowY});
        content->addChild(row, 1);

        auto* line = CCLayerColor::create(kRowLine, kListW, 1.f);
        line->setPosition({0.f, 0.f});
        row->addChild(line, 2);

        auto* logo = createAvatar(repo.logoUrl(mod), mod.hasLogo, mod.name, 28.f, 6.f);
        logo->setPosition({22.f, kRowH * 0.5f});
        row->addChild(logo, 2);

        float textX = 42.f;
        float buttonsLeftX = kListW - 150.f;
        float textMaxW = std::max(60.f, buttonsLeftX - textX - 6.f);

        auto* title = CCLabelBMFont::create(
            fmt::format("{} v{}", mod.name, mod.version).c_str(), "bigFont.fnt");
        title->setScale(0.36f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({textX, kRowH * 0.5f + 10.f});
        fitLabelWidth(title, textMaxW);
        row->addChild(title, 2);

        auto* sub = CCLabelBMFont::create(
            fmt::format("{} {}", loc.getString("modly.by"), mod.authorName).c_str(), "chatFont.fnt");
        sub->setScale(0.42f);
        sub->setAnchorPoint({0.f, 0.5f});
        sub->setOpacity(200);
        sub->setPosition({textX, kRowH * 0.5f - 2.f});
        fitLabelWidth(sub, textMaxW);
        row->addChild(sub, 2);

        float px = textX;
        float py = kRowH * 0.5f - 14.f;
        if (mod.isPrivateRepo) {
            auto* priv = createPill(loc.getString("compat.pending.private_repo"), {220, 145, 50}, 0.24f);
            priv->setPosition({px, py});
            row->addChild(priv, 2);
            px += priv->getContentSize().width + 3.f;
        }
        for (auto const& plat : mod.platforms) {
            auto [lbl, col] = platformBadgeStyle(plat, false);
            auto* pill = createPill(lbl, col, 0.23f);
            if (px + pill->getContentSize().width > buttonsLeftX - 4.f) break;
            pill->setPosition({px, py});
            row->addChild(pill, 2);
            px += pill->getContentSize().width + 3.f;
        }

        auto* rowMenu = ViewportClippedMenu::create(m_viewportNode);
        rowMenu->setContentSize({kListW, kRowH});
        row->addChild(rowMenu, 5);

        auto* viewBtn = paimon::ui::makeButton(
            loc.getString("compat.pending.inspect").c_str(),
            [this, idx]() { onInspectRow(idx); },
            paimon::ui::Btn::Cyan, 42.f, 0.5f, "goldFont.fnt");
        auto* okBtn = paimon::ui::makeButton(
            loc.getString("compat.pending.accept").c_str(),
            [this, idx]() { onReviewRow(idx, "approve"); },
            paimon::ui::Btn::Green, 48.f, 0.5f, "goldFont.fnt");
        auto* rejBtn = paimon::ui::makeButton(
            loc.getString("compat.pending.reject").c_str(),
            [this, idx]() { onReviewRow(idx, "reject"); },
            paimon::ui::Btn::Red, 48.f, 0.5f, "goldFont.fnt");

        rowMenu->addChild(viewBtn);
        rowMenu->addChild(okBtn);
        rowMenu->addChild(rejBtn);
        paimon::ui::layoutButtonRow(
            {viewBtn, okBtn, rejBtn},
            buttonsLeftX, kListW - 6.f, kRowH * 0.5f, 3.f, paimon::ui::RowAlign::Right);
    }

    m_scroll->moveToTop();
}

void CompatModsPendingPopup::onInspectRow(int index) {
    if (index < 0 || index >= static_cast<int>(m_pending.size())) return;
    WeakRef<CompatModsPendingPopup> self = this;
    auto* popup = ModlyModPopup::createForReview(m_pending[index], [self]() {
        if (auto p = self.lock()) {
            if (p->m_onChanged) p->m_onChanged();
            p->fetchQueue();
        }
    });
    if (popup) popup->show();
}

void CompatModsPendingPopup::onReviewRow(int index, std::string const& action) {
    if (index < 0 || index >= static_cast<int>(m_pending.size())) return;
    std::string modId = m_pending[index].id;
    setBusy(true);

    WeakRef<CompatModsPendingPopup> self = this;
    ModlyRepo::get().reviewMod(modId, action, "", [self, action](bool ok, std::string const& msg) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        popup->setBusy(false);
        auto& loc = Localization::get();
        if (!ok) {
            PaimonNotify::show(
                (msg.empty() ? loc.getString("compat.pending.action_error") : msg).c_str(),
                NotificationIcon::Error);
            return;
        }
        PaimonNotify::show(
            loc.getString(action == "approve" ? "compat.pending.accepted_ok" : "compat.pending.rejected_ok").c_str(),
            NotificationIcon::Success);
        if (popup->m_onChanged) popup->m_onChanged();
        // Defer rebuild outside button callback.
        Loader::get()->queueInMainThread([self]() {
            if (auto p = self.lock()) p->fetchQueue();
        });
    });
}

} // namespace paimon::compat_mods
