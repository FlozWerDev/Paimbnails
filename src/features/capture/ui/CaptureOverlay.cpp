#include "../../../utils/FilesystemPath.hpp"
#include "CaptureOverlay.hpp"
#include <Geode/utils/string.hpp>
#include <Geode/utils/file.hpp>
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ClipboardImage.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/FramebufferCapture.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/OverlayManager.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <chrono>
#include <new>
#include <unordered_set>
#include <iomanip>
#include <sstream>
#include "../../../utils/ThreadTracker.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

using namespace cocos2d;
using namespace cocos2d::extension;
using namespace geode::prelude;

CaptureOverlay* CaptureOverlay::s_instance = nullptr;

void CaptureOverlay::show() {
// a second capture replaces the on-screen card: close the old overlay
// synchronously (its in-flight callback is weakref-guarded and no-ops).
    if (s_instance) {
        s_instance->finishClose();
    }

    auto* overlay = CaptureOverlay::create();
    overlay->setID("CaptureOverlay"_spr);

// render above the scene but below the custom cursor.
    if (auto* host = geode::OverlayManager::get()) {
        host->addChild(overlay, 999000);
    } else if (auto* scene = cocos2d::CCDirector::get()->getRunningScene()) {
        scene->addChild(overlay, 99999);
    }
}

void CaptureOverlay::hideOverlay() {
    if (s_instance) {
        s_instance->onClose(nullptr);
    }
}

namespace {
// the docked preview auto-dismisses so it cannot cover later popups.
constexpr float kAutoDismissSeconds = 6.f;
constexpr float kSceneCheckInterval = 0.25f;
}

bool CaptureOverlay::init() {
    if (!CCLayer::init()) return false;
    s_instance = this;

    this->setTouchEnabled(true);
    this->setKeypadEnabled(true);

// remove the card when the scene changes; overlaymanager outlives scenes.
    if (auto* director = CCDirector::get()) {
        m_ownerScene = director->getRunningScene();
        if (auto* scheduler = director->getScheduler()) {
            scheduler->scheduleSelector(
                schedule_selector(CaptureOverlay::checkSceneChanged),
                this, kSceneCheckInterval, false
            );
        }
    }

    m_dimBg = CCLayerColor::create({0, 0, 0, 0});
    if (m_dimBg) {
        this->addChild(m_dimBg);
    }

    this->setVisible(false);
    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->scheduleSelector(
            schedule_selector(CaptureOverlay::triggerCaptureProcess),
            this,
            0.05f,
            0,
            0.0f,
            false
        );
    } else {
        triggerCaptureProcess(0.f);
    }

    return true;
}

void CaptureOverlay::onExit() {
    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        auto* scheduler = director->getScheduler();
        scheduler->unscheduleSelector(
            schedule_selector(CaptureOverlay::checkSceneChanged), this);
        scheduler->unscheduleSelector(
            schedule_selector(CaptureOverlay::onAutoDismiss), this);
        scheduler->unscheduleSelector(
            schedule_selector(CaptureOverlay::triggerCaptureProcess), this);
    }
    CCLayer::onExit();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void CaptureOverlay::startAutoDismissTimer() {
    auto* director = CCDirector::get();
    if (!director || !director->getScheduler()) return;
    auto* scheduler = director->getScheduler();
    scheduler->unscheduleSelector(
        schedule_selector(CaptureOverlay::onAutoDismiss), this);
    scheduler->scheduleSelector(
        schedule_selector(CaptureOverlay::onAutoDismiss),
        this, kAutoDismissSeconds, 0, 0.f, false
    );
}

void CaptureOverlay::onAutoDismiss(float) {
    this->onClose(nullptr);
}

namespace {
void collectVisibleAlerts(cocos2d::CCScene* scene, std::vector<geode::WeakRef<cocos2d::CCNode>>& out) {
    if (!scene) return;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (!child) continue;
        auto* alert = typeinfo_cast<FLAlertLayer*>(child);
        if (alert && alert->isVisible()) out.push_back(child);
    }
}
}

void CaptureOverlay::checkSceneChanged(float) {
    auto* director = CCDirector::get();
    if (!director) return;
    auto* running = director->getRunningScene();
// weakref comparison: the old scene may already be freed, never touch it.
    if (running != m_ownerScene.lock().data()) {
        m_isClosing = true;
        this->removeFromParent();
        return;
    }

// yield to a popup opened after the card docks.
    if (m_docked && !m_isClosing) {
        std::vector<geode::WeakRef<cocos2d::CCNode>> alerts;
        collectVisibleAlerts(running, alerts);
        std::unordered_set<cocos2d::CCNode*> dockedPtrs;
        for (auto const& docked : m_alertsAtDock) dockedPtrs.insert(docked.lock().data());
        for (auto const& a : alerts) {
            if (!dockedPtrs.contains(a.lock().data())) {
                this->onClose(nullptr);
                return;
            }
        }
    }
}

void CaptureOverlay::registerWithTouchDispatcher() {
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -505, true);
}

bool CaptureOverlay::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (m_isClosing) return false;
// invisible until the capture lands: never swallow game/pause touches underneath.
    if (!this->isVisible()) return false;
    auto touchPos = touch->getLocation();

    if (m_previewCard && m_previewCard->isVisible()) {
        auto localPos = m_previewCard->convertToNodeSpace(touchPos);
        auto cardSize = m_previewCard->getContentSize();
        constexpr float kBtnRowH = 22.f;
        CCRect rect = CCRect{-5.f, -5.f, cardSize.width + 10.f, cardSize.height + kBtnRowH + 10.f};
        if (!rect.containsPoint(localPos)) {
            this->onClose(nullptr);
            return false;
        }
        return true;
    }
    return false;
}

void CaptureOverlay::onClose(CCObject*) {
    if (m_isClosing) return;
    m_isClosing = true;

    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->unscheduleSelector(
            schedule_selector(CaptureOverlay::onAutoDismiss), this);
    }

    this->setTouchEnabled(false);

    if (m_previewCard && m_previewCard->isVisible()) {
        if (m_previewMenu) {
            auto* children = m_previewMenu->getChildren();
            if (children) {
                for (auto* child : CCArrayExt<CCNode*>(children)) {
                    if (auto* btn = typeinfo_cast<CCMenuItemSpriteExtra*>(child)) {
                        if (auto* img = btn->getNormalImage()) {
                            img->runAction(CCFadeTo::create(0.15f, 0));
                        }
                    }
                }
            }
        }

        if (m_flyCardBg) {
            m_flyCardBg->runAction(CCFadeTo::create(0.3f, 0));
        }

        if (m_dimBg) {
            m_dimBg->runAction(CCFadeTo::create(0.3f, 0));
        }

        auto* scaleDown = CCScaleTo::create(0.35f, 0.3f);
        auto* moveOff = CCMoveBy::create(0.35f, {20.f, -15.f});
        auto* spawn = CCSpawn::create(scaleDown, moveOff, nullptr);
        auto* ease = CCEaseExponentialIn::create(spawn);
        auto* callback = CCCallFunc::create(this, callfunc_selector(CaptureOverlay::finishClose));

        m_previewCard->runAction(CCSequence::create(ease, callback, nullptr));
        return;
    }

    if (m_dimBg) {
        m_dimBg->runAction(CCFadeTo::create(0.2f, 0));
    }
    finishClose();
}

void CaptureOverlay::finishClose() {
    this->removeFromParent();
}

void CaptureOverlay::triggerCaptureProcess(float) {
    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->unscheduleSelector(
            schedule_selector(CaptureOverlay::triggerCaptureProcess), this
        );
    }

    geode::WeakRef<CaptureOverlay> weakSelf = this;
    FramebufferCapture::requestCapture(
        0,
        [weakSelf](bool success, cocos2d::CCTexture2D* texture, std::shared_ptr<uint8_t> rgba, int w, int h) {
            auto self = weakSelf.lock();
            if (!self) return;
// replaced or scene-changed mid-flight: never resurrect the overlay.
            if (self->m_isClosing || !self->getParent()) return;
            self->setVisible(true);

            if (success && texture) {
                self->m_capturedTexture = texture;
                self->m_rgbaBuffer = rgba;
                self->m_captureWidth = w;
                self->m_captureHeight = h;

#if defined(GEODE_IS_WINDOWS)
                {
                    auto rgbaCopy = rgba;
                    int const cw = w;
                    int const ch = h;
                    paimon::ThreadTracker::get().spawn([rgbaCopy, cw, ch]() {
                        geode::utils::thread::setName("Paimon Clipboard Image");
                        if (paimon::isRuntimeShuttingDown()) return;
                        bool const ok = paimon::copyRGBAToClipboard(rgbaCopy.get(), cw, ch);
                        Loader::get()->queueInMainThread([ok]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            if (ok) {
                                PaimonNotify::show(
                                    paimon::loc::tx("Captura copiada al portapapeles", "Screenshot copied to clipboard"),
                                    NotificationIcon::Success
                                );
                            } else {
                                PaimonNotify::show(
                                    paimon::loc::tx("No se pudo copiar al portapapeles", "Could not copy to clipboard"),
                                    NotificationIcon::Warning
                                );
                            }
                        });
                    });
                }
#else
                PaimonNotify::show(paimon::loc::tx("Captura lista", "Screenshot ready"), NotificationIcon::Success);
#endif

                if (self->m_dimBg) {
                    self->m_dimBg->runAction(CCFadeTo::create(0.25f, 120));
                }

                self->playFlyToBottomRightAnimation();
            } else {
                PopupManager::get().alert(
                    "Error",
                    paimon::loc::tx("No se pudo realizar la captura de pantalla.", "Could not take the screenshot.")
                ).showInstant();
                self->onClose(nullptr);
            }
        },
    nullptr,
    false,
    false
    );
}

void CaptureOverlay::playFlyToBottomRightAnimation() {
    if (!m_capturedTexture) return;

    auto winSize = CCDirector::get()->getWinSize();

    constexpr float kCardW = 190.f;
    constexpr float kCardH = 110.f;
    constexpr float kMargin = 15.f;
    constexpr float kCornerR = 8.f;

    m_previewCard = CCNode::create();
    m_previewCard->setContentSize({kCardW, kCardH});
    m_previewCard->setAnchorPoint({1.f, 0.f});
    m_previewCard->ignoreAnchorPointForPosition(false);
    m_previewCard->setPosition({winSize.width - kMargin, kMargin});
    this->addChild(m_previewCard, 5);

    m_flyCardBg = paimon::SpriteHelper::createColorPanel(
        kCardW, kCardH, cocos2d::ccColor3B{20, 20, 25}, 230, kCornerR
    );
    if (m_flyCardBg) {
        m_flyCardBg->setPosition({0.f, 0.f});
        m_flyCardBg->setOpacity(0);
        m_previewCard->addChild(m_flyCardBg, 0);
        m_flyCardBg->runAction(CCFadeTo::create(0.5f, 255));
    }

    if (m_capturedTexture) {
        float clipW = kCardW - 6.f;
        float clipH = kCardH - 6.f;

        auto* stencil = paimon::SpriteHelper::createRoundedRectStencil(
            clipW, clipH, kCornerR
        );

        m_flyClipNode = stencil ? CCClippingNode::create(stencil) : nullptr;
        if (!m_flyClipNode) return;
        m_flyClipNode->setAlphaThreshold(0.05f);
        m_flyClipNode->setContentSize({clipW, clipH});
        m_flyClipNode->setAnchorPoint({0.5f, 0.5f});
        m_flyClipNode->ignoreAnchorPointForPosition(false);
        m_flyClipNode->setPosition({kCardW / 2.f, kCardH / 2.f});
        m_previewCard->addChild(m_flyClipNode, 1);

        auto* cardPreviewSpr = CCSprite::createWithTexture(m_capturedTexture.data());
        if (cardPreviewSpr) {
            float imgW = m_capturedTexture->getContentSize().width;
            float imgH = m_capturedTexture->getContentSize().height;

            float coverScale = std::max(clipW / imgW, clipH / imgH);
            cardPreviewSpr->setScale(coverScale);
            cardPreviewSpr->setAnchorPoint({0.5f, 0.5f});
            cardPreviewSpr->setPosition({clipW / 2.f, clipH / 2.f});
            m_flyClipNode->addChild(cardPreviewSpr);
        }
    }

    float cardWorldCX = winSize.width - kMargin - kCardW / 2.f;
    float cardWorldCY = kMargin + kCardH / 2.f;

    float startScale = std::max(winSize.width / kCardW, winSize.height / kCardH) * 1.1f;

    float targetX = winSize.width - kMargin;
    float targetY = kMargin;

    float startX = targetX + (winSize.width / 2.f - cardWorldCX) * 1.0f;
    float startY = targetY + (winSize.height / 2.f - cardWorldCY) * 1.0f;

    m_previewCard->setPosition({startX, startY});
    m_previewCard->setScale(startScale);

    auto* moveTo = CCMoveTo::create(0.7f, {targetX, targetY});
    auto* scaleTo = CCScaleTo::create(0.7f, 1.0f);
    auto* spawn = CCSpawn::create(moveTo, scaleTo, nullptr);
    auto* ease = CCEaseExponentialOut::create(spawn);

    auto* callback = CCCallFunc::create(this, callfunc_selector(CaptureOverlay::revealPreviewControls));

    m_previewCard->runAction(CCSequence::create(ease, callback, nullptr));
}

void CaptureOverlay::revealPreviewControls() {
    if (!m_previewCard) return;

    constexpr float kCardW = 190.f;
    constexpr float kCardH = 110.f;
    constexpr float kBtnRowH = 22.f;

    m_previewMenu = CCMenu::create();
    m_previewMenu->setPosition({0.f, 0.f});
    m_previewCard->addChild(m_previewMenu, 10);

    auto setButtonInvisible = [](CCMenuItemSpriteExtra* btn) {
        if (!btn) return;
        if (auto* img = btn->getNormalImage()) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(img)) {
                rgba->setOpacity(0);
            }
        }
    };

    auto* dlSpr = CCSprite::createWithSpriteFrameName("GJ_downloadBtn_001.png");
    dlSpr->setScale(0.65f);
    auto* dlBtn = CCMenuItemSpriteExtra::create(
        dlSpr, this, menu_selector(CaptureOverlay::onDownload)
    );
    dlBtn->setPosition({kCardW - 60.f, kCardH + kBtnRowH / 2.f + 2.f});
    setButtonInvisible(dlBtn);
    m_previewMenu->addChild(dlBtn);

    auto* folderSpr = CCSprite::createWithSpriteFrameName("gj_folderBtn_001.png");
    folderSpr->setScale(0.6f);
    auto* folderCircle = CircleButtonSprite::create(
        folderSpr,
        CircleBaseColor::Green,
        CircleBaseSize::Medium
    );
    CCNode* folderBtnSpr = folderCircle ? static_cast<CCNode*>(folderCircle) : static_cast<CCNode*>(folderSpr);
    folderBtnSpr->setScale(0.5f);
    auto* folderBtn = CCMenuItemSpriteExtra::create(
        folderBtnSpr, this, menu_selector(CaptureOverlay::onOpenFolder)
    );
    folderBtn->setPosition({kCardW - 25.f, kCardH + kBtnRowH / 2.f + 2.f});
    setButtonInvisible(folderBtn);
    m_previewMenu->addChild(folderBtn);

    auto* dismissSpr = CCSprite::createWithSpriteFrameName("GJ_closeBtn_001.png");
    dismissSpr->setScale(0.4f);
    auto* dismissBtn = CCMenuItemSpriteExtra::create(
        dismissSpr, this, menu_selector(CaptureOverlay::onClose)
    );
    dismissBtn->setPosition({12.f, kCardH + kBtnRowH / 2.f + 2.f});
    setButtonInvisible(dismissBtn);
    m_previewMenu->addChild(dismissBtn);

    float fadeDelay = 0.05f;
    float fadeDuration = 0.3f;

    auto fadeInBtn = [&](CCMenuItemSpriteExtra* btn, float delay) {
        if (!btn) return;
        if (auto* img = btn->getNormalImage()) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(img)) {
                rgba->setOpacity(0);
            }
            img->runAction(CCSequence::create(
                CCDelayTime::create(delay),
                CCFadeTo::create(fadeDuration, 255),
                nullptr
            ));
        }
    };

    fadeInBtn(dismissBtn, fadeDelay);
    fadeInBtn(dlBtn, fadeDelay + 0.05f);
    fadeInBtn(folderBtn, fadeDelay + 0.1f);

// once docked, release the fullscreen dim; the card behaves like a toast.
    if (m_dimBg) {
        m_dimBg->stopAllActions();
        m_dimBg->runAction(CCFadeTo::create(0.3f, 0));
    }

    m_docked = true;
    m_alertsAtDock.clear();
    if (auto* director = CCDirector::get()) {
        collectVisibleAlerts(director->getRunningScene(), m_alertsAtDock);
    }
    startAutoDismissTimer();
}

void CaptureOverlay::onDownload(CCObject*) {
    using paimon::loc::tx;
    if (!m_rgbaBuffer) {
        PaimonNotify::show(tx("No hay datos de captura disponibles.", "No capture data available."), NotificationIcon::Error);
        return;
    }

    auto capturesDir = paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "captures";
    std::error_code ec;
    if (!std::filesystem::exists(capturesDir, ec)) {
        std::filesystem::create_directories(capturesDir, ec);
        if (ec) {
            PaimonNotify::show(tx("Error al crear carpeta de capturas.", "Failed to create captures folder."), NotificationIcon::Error);
            return;
        }
    }

    auto now = std::chrono::system_clock::now();
    auto in_time_t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf;
    #ifdef GEODE_IS_WINDOWS
    localtime_s(&tmBuf, &in_time_t);
    #else
    localtime_r(&in_time_t, &tmBuf);
    #endif

    std::stringstream ss;
    ss << "screenshot_" << std::put_time(&tmBuf, "%Y%m%d_%H%M%S") << ".png";
    auto filePath = capturesDir / ss.str();

// worker outlives this scope.
    size_t dataSize = static_cast<size_t>(m_captureWidth) * m_captureHeight * 4;
    auto* rawCopy = new (std::nothrow) uint8_t[dataSize];
    if (!rawCopy) {
        log::warn("[CaptureOverlay] Out of memory copying screenshot {}x{}", m_captureWidth, m_captureHeight);
        PaimonNotify::show(
            paimon::loc::tx("Error al guardar la captura.", "Failed to save screenshot."),
            NotificationIcon::Error
        );
        return;
    }
    std::shared_ptr<uint8_t> bufCopy(rawCopy, std::default_delete<uint8_t[]>());
    std::memcpy(bufCopy.get(), m_rgbaBuffer.get(), dataSize);
    int w = m_captureWidth, h = m_captureHeight;

    PaimonNotify::show(tx("Guardando captura...", "Saving screenshot..."), NotificationIcon::Info);

    startAutoDismissTimer();

    paimon::ThreadTracker::get().spawn([bufCopy, w, h, filePath]() {
        geode::utils::thread::setName("Paimon Capture Save");
        if (paimon::isRuntimeShuttingDown()) return;
        if (ImageConverter::saveRGBAToPNG(bufCopy.get(), w, h, filePath)) {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([filePath]() {
                if (paimon::isRuntimeShuttingDown()) return;
                PaimonNotify::show(
                    paimon::loc::tx("Captura de pantalla guardada con exito!", "Screenshot saved successfully!"),
                    NotificationIcon::Success
                );
            });
        } else {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([]() {
                if (paimon::isRuntimeShuttingDown()) return;
                PaimonNotify::show(
                    paimon::loc::tx("Error al guardar la captura.", "Failed to save screenshot."),
                    NotificationIcon::Error
                );
            });
        }
    });
}

void CaptureOverlay::onOpenFolder(CCObject*) {
    using paimon::loc::tx;
    startAutoDismissTimer();

    auto capturesDir = paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "captures";
    std::error_code ec;
    std::filesystem::create_directories(capturesDir, ec);

    // openfolder keeps the path wide: shellexecutea mangles non-ascii user dirs silently.
#if defined(GEODE_IS_MOBILE)
    geode::utils::clipboard::write(paimon::paths::toUtf8(capturesDir));
    PaimonNotify::show(fmt::format(fmt::runtime(tx("Capturas (ruta copiada): {}", "Captures (path copied): {}")), paimon::paths::toUtf8(capturesDir)),
        NotificationIcon::Info, 3.0f);
#else
    if (ec || !geode::utils::file::openFolder(paimon::paths::toSdkPath(capturesDir))) {
        PaimonNotify::show(tx("No se pudo abrir la carpeta de capturas.", "Could not open captures folder."),
            NotificationIcon::Error);
        return;
    }

    PaimonNotify::show(tx("Carpeta de capturas abierta.", "Captures folder opened."), NotificationIcon::Success);
#endif
}
