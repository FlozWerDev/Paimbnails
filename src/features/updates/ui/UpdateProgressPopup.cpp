#include "UpdateProgressPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../services/UpdateChecker.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::updates {

namespace {
std::string tr(char const* key, char const* fallback) {
    auto value = Localization::get().getString(key);
    if (value == key && fallback && *fallback) return fallback;
    return value;
}

std::string formatBytes(uint64_t b) {
    constexpr double kKB = 1024.0;
    constexpr double kMB = 1024.0 * 1024.0;
    if (b >= static_cast<uint64_t>(kMB)) return fmt::format("{:.2f} MB", b / kMB);
    if (b >= static_cast<uint64_t>(kKB)) return fmt::format("{:.1f} KB", b / kKB);
    return fmt::format("{} B", b);
}

}

UpdateProgressPopup* UpdateProgressPopup::create(
    std::string url, std::string version, std::function<void()> onInstalled
) {
    auto ret = new UpdateProgressPopup();
    if (ret && ret->init(std::move(url), std::move(version), std::move(onInstalled))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool UpdateProgressPopup::init(
    std::string url, std::string version, std::function<void()> onInstalled
) {
    if (!PaimonPopup::init(360.f, 200.f)) return false;
    paimon::markDynamicPopup(this);
    this->setTitle(tr("pai.update.title", "Downloading update"));
    this->addInfoButton(tr("pai.update.title", "Downloading update"),
        "Paimbnails is downloading the new version. Keep this open until it finishes; the update is "
        "applied the next time you <cy>restart</c> the game. <cr>Cancel</c> stops the download.");

    m_url = std::move(url);
    m_version = std::move(version);
    m_onInstalled = std::move(onInstalled);

    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    auto& checker = UpdateChecker::get();

    std::string verLine;
    if (!m_version.empty()) {
        verLine = fmt::format("v{} -> {}", checker.localVersion(), m_version);
    } else {
        verLine = fmt::format("v{}", checker.localVersion());
    }
    auto versionsLbl = CCLabelBMFont::create(verLine.c_str(), "bigFont.fnt");
    versionsLbl->setScale(0.45f);
    versionsLbl->setPosition({cx, content.height - 40.f});
    versionsLbl->setColor({200, 200, 200});
    m_mainLayer->addChild(versionsLbl);

    m_statusLabel = CCLabelBMFont::create(
        tr("pai.update.starting", "Starting...").c_str(),
        "bigFont.fnt"
    );
    m_statusLabel->setScale(0.4f);
    m_statusLabel->setPosition({cx, content.height - 65.f});
    m_mainLayer->addChild(m_statusLabel);

    float barW = 280.f;
    float barH = 16.f;
    float barY = content.height / 2.f - 5.f;

    auto barInset = paimon::ui::makeInset({barW + 16.f, barH + 16.f}, 95);
    barInset->setPosition({cx - (barW + 16.f) / 2.f, barY - 8.f});
    m_mainLayer->addChild(barInset);

    auto barBg = CCLayerColor::create(ccc4(20, 20, 30, 230));
    barBg->setContentSize({barW, barH});
    barBg->setPosition({cx - barW / 2.f, barY});
    m_mainLayer->addChild(barBg);
    m_barBg = barBg;

    auto barFill = CCLayerColor::create(ccc4(80, 200, 255, 255));
    barFill->setContentSize({0.f, barH});
    barFill->setPosition({0.f, 0.f});
    barBg->addChild(barFill);
    m_barFill = barFill;

    m_percentLabel = CCLabelBMFont::create("0%", "bigFont.fnt");
    m_percentLabel->setScale(0.4f);
    m_percentLabel->setPosition({cx, barY - 18.f});
    m_mainLayer->addChild(m_percentLabel);

    m_actionMenu = CCMenu::create();
    m_actionMenu->setPosition({cx, 30.f});
    m_actionMenu->setContentSize({content.width, 40.f});
    m_mainLayer->addChild(m_actionMenu);

    auto cancelSpr = ButtonSprite::create(
        tr("pai.update.cancel", "Cancel").c_str(),
        "bigFont.fnt", "GJ_button_06.png", .8f
    );
    cancelSpr->setScale(0.6f);
    m_cancelBtn = CCMenuItemSpriteExtra::create(
        cancelSpr, this, menu_selector(UpdateProgressPopup::onCancel)
    );
    m_actionMenu->addChild(m_cancelBtn);

    auto restartSpr = ButtonSprite::create(
        tr("pai.update.restart", "Restart").c_str(),
        "goldFont.fnt", "GJ_button_01.png", .8f
    );
    restartSpr->setScale(0.6f);
    m_restartBtn = CCMenuItemSpriteExtra::create(
        restartSpr, this, menu_selector(UpdateProgressPopup::onRestart)
    );
    m_restartBtn->setVisible(false);
    m_actionMenu->addChild(m_restartBtn);

    m_actionMenu->setLayout(
        RowLayout::create()
            ->setGap(20.f)
            ->setAxisAlignment(AxisAlignment::Center)
    );
    m_actionMenu->updateLayout();

    this->setKeyboardEnabled(true);

    this->startDownload();
    return true;
}

void UpdateProgressPopup::startDownload() {
    if (m_url.empty()) {
        this->onDone(false, "no download url");
        return;
    }

    paimon::SafeNodeHandle<UpdateProgressPopup> self(this);

    UpdateChecker::get().downloadRelease(
        m_url,
        m_version,
        [self](uint64_t received, uint64_t total) {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([self, received, total]() {
                if (paimon::isRuntimeShuttingDown()) return;
                if (auto p = self.lock(); p && p->getParent()) p->onProgress(received, total);
            });
        },
        [self](bool ok, std::string msg) {
            // a sync response may land before init finishes: re-enqueue it.
            Loader::get()->queueInMainThread([self, ok, msg]() {
                if (paimon::isRuntimeShuttingDown()) return;
                if (auto p = self.lock(); p && p->getParent()) p->onDone(ok, msg);
            });
        }
    );
}

void UpdateProgressPopup::onProgress(uint64_t received, uint64_t total) {
    if (m_finished) return;

    float ratio = (total > 0) ? static_cast<float>(received) / static_cast<float>(total) : 0.f;
    if (ratio < 0.f) ratio = 0.f;
    if (ratio > 1.f) ratio = 1.f;

    if (m_barBg && m_barFill) {
        float barW = m_barBg->getContentSize().width;
        m_barFill->setContentSize({barW * ratio, m_barFill->getContentSize().height});
    }

    if (m_percentLabel) {
        m_percentLabel->setString(fmt::format("{:.1f}%", ratio * 100.f).c_str());
    }

    if (m_statusLabel) {
        std::string s;
        if (total > 0) {
            s = fmt::format("{} / {}", formatBytes(received), formatBytes(total));
        } else {
            s = fmt::format("{}", formatBytes(received));
        }
        m_statusLabel->setString(s.c_str());
    }
}

void UpdateProgressPopup::onDone(bool ok, std::string const& msgOrPath) {
    m_finished = true;

    if (ok) {
        if (m_statusLabel) {
            m_statusLabel->setString(tr("pai.update.ready", "Update ready. Restart to install.").c_str());
            m_statusLabel->setColor({120, 255, 120});
        }
        if (m_barFill && m_barBg) {
            m_barFill->setContentSize(m_barBg->getContentSize());
        }
        if (m_percentLabel) m_percentLabel->setString("100%");
        if (m_cancelBtn) m_cancelBtn->setVisible(false);
        if (m_restartBtn) m_restartBtn->setVisible(true);
        if (m_onInstalled) m_onInstalled();
    } else {
        if (m_statusLabel) {
            m_statusLabel->setString(
                fmt::format("{}: {}", tr("pai.update.failed", "Failed"), msgOrPath).c_str()
            );
            m_statusLabel->setColor({255, 110, 110});
        }
        if (m_cancelBtn) {
            if (auto spr = typeinfo_cast<ButtonSprite*>(m_cancelBtn->getNormalImage())) {
                spr->setString(tr("pai.update.close", "Close").c_str());
            }
        }
    }

    if (m_actionMenu) m_actionMenu->updateLayout();
}

void UpdateProgressPopup::onCancel(CCObject*) {
    if (!m_finished) {
        UpdateChecker::get().cancelDownload();
    }
    this->onClose(nullptr);
}

void UpdateProgressPopup::onRestart(CCObject*) {
    if (!UpdateChecker::get().restartToApplyPendingUpdate()) {
        geode::utils::game::restart(true);
    }
}

void UpdateProgressPopup::onClose(CCObject* sender) {
    // esc/back key lands here instead of oncancel: stop the download too.
    if (!m_finished) UpdateChecker::get().cancelDownload();
    m_finished = true;
    Popup::onClose(sender);
}

} // namespace paimon::updates
