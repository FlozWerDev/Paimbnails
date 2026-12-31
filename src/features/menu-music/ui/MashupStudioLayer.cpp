#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/JsonHelper.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MusicChannel.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include "MashupStudioLayer.hpp"
#include "MashupExportPopup.hpp"
#include "ToolInstallPopupBase.hpp"

#include "../services/FfmpegBootstrap.hpp"
#include "../services/MenuMusicCopy.hpp"
#include "../services/MenuMusicLibrary.hpp"
#include "../services/MenuMusicPlayer.hpp"
#include "../../menu-loop/services/MenuLoopManager.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/file.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <vector>

#include <fmod.hpp>
#include <fmt/format.h>
#include <matjson.hpp>

using namespace geode::prelude;

namespace paimon::menumusic {

namespace {

namespace ui = paimon::ui;
namespace kit = paimon::configkit;
using paimon::loc::tx;

constexpr float kRulerH = 14.f;
constexpr float kHScrollBarH = 6.f;
constexpr float kRowH = 19.f;
constexpr float kRowStep = 21.f;
constexpr int kVisibleRows = 4;
constexpr float kSourceRowH = 19.f;
constexpr float kMinZoom = 1.0f;
constexpr float kMaxZoom = 16.0f;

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
            for (CCNode* node = vp.data(); node != nullptr; node = node->getParent()) {
                if (!node->isVisible()) return false;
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

NineSlice* makeGDFrame(
    char const* texture,
    CCSize size,
    float scaleMult = 0.48f,
    GLubyte opacity = 255,
    ccColor3B color = {255, 255, 255}
) {
    auto* frame = paimon::SpriteHelper::safeCreateNineSliceFromFile(texture);
    if (!frame) return nullptr;
    frame->setScaleMultiplier(scaleMult);
    frame->setContentSize(size);
    frame->setAnchorPoint({0.f, 0.f});
    frame->setOpacity(opacity);
    frame->setColor(color);
    return frame;
}

CCSprite* makeGDIcon(char const* frame, float targetSize, ccColor3B color = {255, 255, 255}) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frame);
    if (!spr) return nullptr;
    auto const sz = spr->getContentSize();
    float const maxSide = std::max(1.f, std::max(sz.width, sz.height));
    spr->setScale(targetSize / maxSide);
    spr->setColor(color);
    return spr;
}

void updateButtonInPlace(
    CCMenuItemSpriteExtra* item,
    char const* text,
    ui::Btn skin,
    ccColor3B labelColor = {255, 255, 255}
) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    if (auto* btn = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (text) btn->setString(text);
        ui::setButtonSkin(item, skin);
        if (btn->m_label) {
            float const inner = std::max(8.f, btn->getContentSize().width - 14.f);
            btn->m_label->limitLabelWidth(inner, btn->m_scale, 0.1f);
            btn->m_label->setColor(labelColor);
        }
        item->updateSprite();
        item->setScale(baseScale);
        item->m_baseScale = baseScale;
    }
}

std::string formatDurationShort(int ms) {
    int const totalSec = std::max(0, ms) / 1000;
    return fmt::format("{}:{:02}", totalSec / 60, totalSec % 60);
}

ccColor4F clipColor(int index) {
    static constexpr ccColor4F kColors[] = {
        {0.25f, 0.72f, 1.00f, 0.90f},
        {0.35f, 0.90f, 0.48f, 0.90f},
        {0.96f, 0.46f, 0.74f, 0.90f},
        {1.00f, 0.76f, 0.28f, 0.90f},
        {0.68f, 0.52f, 1.00f, 0.90f},
        {1.00f, 0.48f, 0.38f, 0.90f},
    };
    return kColors[static_cast<std::size_t>(std::abs(index)) % (sizeof(kColors) / sizeof(kColors[0]))];
}

std::string stemLabel(std::string const& path) {
    if (path.empty()) return {};
    return paimon::paths::toUtf8(paimon::paths::fromUtf8(path).stem());
}

bool regularFileExists(std::filesystem::path const& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

std::string formatDurationPrecise(int ms) {
    int const clamped = std::max(0, ms);
    int const totalSec = clamped / 1000;
    int const tenths = (clamped % 1000) / 100;
    return fmt::format("{}:{:02}.{}", totalSec / 60, totalSec % 60, tenths);
}

class MashupRenamePopup : public PaimonPopup {
public:
    static MashupRenamePopup* create(
        std::string currentName,
        std::function<void(std::string)> onConfirm
    ) {
        auto* ret = new MashupRenamePopup();
        if (ret && ret->init(std::move(currentName), std::move(onConfirm))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    bool init(std::string currentName, std::function<void(std::string)> onConfirm) {
        if (!PaimonPopup::init(330.f, 148.f)) return false;
        paimon::markDynamicPopup(this);
        m_onConfirm = std::move(onConfirm);

        setTitle(tx("Renombrar Mashup", "Rename Mashup"), "goldFont.fnt", 0.56f, 18.f);
        addCorners(SideArtStyle::PopupGold, 0.50f, false);

        auto const size = m_mainLayer->getContentSize();
        m_input = geode::TextInput::create(size.width - 54.f, tx("Nombre del mashup", "Mashup name"), "chatFont.fnt");
        if (m_input) {
            m_input->setCommonFilter(CommonFilter::Text);
            m_input->setMaxCharCount(48);
            m_input->setString(currentName);
            m_input->setPosition({size.width * 0.5f, size.height * 0.5f + 4.f});
            m_input->setID("mashup-rename-input"_spr);
            m_mainLayer->addChild(m_input, 3);
        }

        auto* menu = ui::makeZeroMenu("mashup-rename-menu"_spr);
        m_mainLayer->addChild(menu, 4);

        auto* cancelBtn = ui::makeButton(tx("Cancelar", "Cancel"), [this] { this->onClose(nullptr); },
            ui::Btn::Gray, 90.f, 0.44f, "bigFont.fnt");
        if (cancelBtn) {
            cancelBtn->setPosition({size.width * 0.5f - 54.f, 28.f});
            menu->addChild(cancelBtn);
        }
        auto* saveBtn = ui::makeButton(tx("Guardar", "Save"), [this] {
            std::string name = m_input ? std::string(m_input->getString()) : std::string();
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\r' || name.back() == '\n')) {
                name.pop_back();
            }
            if (name.empty()) {
                Notification::create(tx("Escribe un nombre.", "Enter a name."), NotificationIcon::Warning)->show();
                return;
            }
            auto cb = std::move(m_onConfirm);
            this->onClose(nullptr);
            if (cb) cb(std::move(name));
        }, ui::Btn::Green, 90.f, 0.44f, "bigFont.fnt");
        if (saveBtn) {
            saveBtn->setPosition({size.width * 0.5f + 54.f, 28.f});
            menu->addChild(saveBtn);
        }
        return true;
    }

    void onExit() override {
        paimon::ui::unfocusGeodeTextInputsRecursive(this);
        paimon::ui::detachGeodeTextInputsRecursive(this);
        m_input = nullptr;
        Popup::onExit();
    }

    geode::TextInput* m_input = nullptr;
    std::function<void(std::string)> m_onConfirm;
};

class MashupProjectsPopup : public PaimonPopup {
public:
    using SaveFn = std::function<bool(std::string&)>;
    using LoadFn = std::function<bool(std::filesystem::path const&)>;
    using SummaryFn = std::function<std::string(std::filesystem::path const&)>;

    static MashupProjectsPopup* create(
        std::filesystem::path dir,
        std::string currentName,
        SaveFn onSave,
        LoadFn onLoad,
        SummaryFn summarize
    ) {
        auto* ret = new MashupProjectsPopup();
        if (ret && ret->init(std::move(dir), std::move(currentName),
                std::move(onSave), std::move(onLoad), std::move(summarize))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    bool init(
        std::filesystem::path dir,
        std::string currentName,
        SaveFn onSave,
        LoadFn onLoad,
        SummaryFn summarize
    ) {
        if (!PaimonPopup::init(410.f, 260.f)) return false;
        paimon::markDynamicPopup(this);
        m_dir = std::move(dir);
        m_currentName = std::move(currentName);
        m_onSave = std::move(onSave);
        m_onLoad = std::move(onLoad);
        m_summarize = std::move(summarize);

        setTitle(tx("Proyectos de Mashup", "Mashup Projects"), "goldFont.fnt", 0.58f, 19.f);
        addCorners(SideArtStyle::PopupGold, 0.56f, false);

        auto const size = m_mainLayer->getContentSize();
        auto* topMenu = ui::makeZeroMenu("mashup-projects-top-menu"_spr);
        m_mainLayer->addChild(topMenu, 5);

        std::string const saveLabel = fmt::format(
            fmt::runtime(tx("Guardar: {}", "Save: {}")),
            m_currentName.size() > 18 ? (m_currentName.substr(0, 16) + "..") : m_currentName);
        if (auto* saveBtn = ui::makeButton(saveLabel.c_str(), [this] {
            if (!m_onSave) return;
            std::string savedName;
            if (m_onSave(savedName)) {
                Notification::create(
                    fmt::format(fmt::runtime(tx("Proyecto guardado: {}", "Project saved: {}")), savedName),
                    NotificationIcon::Success, 2.5f)->show();
                this->rebuildList();
            } else {
                Notification::create(
                    tx("No se pudo guardar el proyecto.", "Could not save project."),
                    NotificationIcon::Error, 3.f)->show();
            }
        }, ui::Btn::Green, 210.f, 0.42f, "bigFont.fnt")) {
            saveBtn->setPosition({size.width * 0.5f, size.height - 50.f});
            topMenu->addChild(saveBtn);
        }

        float const listX = 24.f;
        float const listY = 20.f;
        float const listW = size.width - 56.f;
        float const listH = size.height - 92.f;

        if (auto* wellBg = CCLayerColor::create({16, 30, 62, 255}, listW, listH)) {
            wellBg->setPosition({listX, listY});
            m_mainLayer->addChild(wellBg, 2);
        }
        m_scroll = ScrollLayer::create({listW, listH}, false, true);
        if (m_scroll) {
            m_scroll->setAnchorPoint({0.f, 0.f});
            m_scroll->setPosition({listX, listY});
            m_scroll->setStealingTouches(true);
            m_mainLayer->addChild(m_scroll, 3);
        }
        if (auto* borders = ListBorders::create()) {
            borders->setContentSize({listW, listH});
            borders->setPosition({listX + listW * 0.5f, listY + listH * 0.5f});
            m_mainLayer->addChild(borders, 5);
        }
        if (m_scroll) {
            m_scrollbar = Scrollbar::create(m_scroll);
            if (m_scrollbar) {
                m_scrollbar->setPosition({listX + listW + 10.f, listY + listH * 0.5f});
                m_mainLayer->addChild(m_scrollbar, 6);
            }
        }
        m_emptyLabel = CCLabelBMFont::create(
            tx("No hay proyectos guardados todavia.", "No saved projects yet."), "chatFont.fnt");
        if (m_emptyLabel) {
            m_emptyLabel->setScale(0.42f);
            m_emptyLabel->setColor(ui::palette::muted);
            m_emptyLabel->setPosition({listX + listW * 0.5f, listY + listH * 0.5f});
            m_mainLayer->addChild(m_emptyLabel, 7);
        }

        rebuildList();
        return true;
    }

    void rebuildList() {
        if (!m_scroll || !m_scroll->m_contentLayer) return;
        auto* content = m_scroll->m_contentLayer;
        content->removeAllChildren();

        std::vector<std::filesystem::path> files;
        std::error_code ec;
        std::filesystem::create_directories(m_dir, ec);
        paimon::paths::forEachDirectoryEntry(m_dir, [&](std::filesystem::directory_entry const& entry) {
            std::error_code fEc;
            if (!entry.is_regular_file(fEc) || fEc) return;
            if (mashupLowerCase(paimon::paths::toUtf8(entry.path().extension())) == ".json") {
                files.push_back(entry.path());
            }
        });
        std::sort(files.begin(), files.end(), [](auto const& a, auto const& b) {
            return mashupLowerCase(paimon::paths::toUtf8(a.stem())) <
                   mashupLowerCase(paimon::paths::toUtf8(b.stem()));
        });

        if (m_emptyLabel) m_emptyLabel->setVisible(files.empty());

        constexpr float kItemH = 30.f;
        float const listW = m_scroll->getContentSize().width;
        float const listH = m_scroll->getContentSize().height;
        float const totalH = std::max(listH, static_cast<float>(files.size()) * kItemH);
        content->setContentSize({listW, totalH});

        auto* menu = ViewportClippedMenu::create(m_scroll);
        if (menu) content->addChild(menu, 4);

        WeakRef<MashupProjectsPopup> weak = this;
        for (std::size_t i = 0; i < files.size(); ++i) {
            auto const& path = files[i];
            float const rowY = totalH - static_cast<float>(i + 1) * kItemH;
            ccColor4B const bg = (i % 2 == 0)
                ? ccColor4B{22, 40, 82, 255}
                : ccColor4B{30, 52, 102, 255};
            auto* row = CCNode::create();
            row->setContentSize({listW, kItemH});
            row->setPosition({0.f, rowY});
            if (auto* stripe = CCLayerColor::create(bg, listW, kItemH)) row->addChild(stripe, 0);
            if (auto* line = CCLayerColor::create({0, 0, 0, 75}, listW, 1.f)) row->addChild(line, 1);

            std::string const name = paimon::paths::toUtf8(path.stem());
            std::string const info = m_summarize ? m_summarize(path) : std::string();

            if (auto* nameLbl = CCLabelBMFont::create(name.c_str(), "goldFont.fnt")) {
                nameLbl->setAnchorPoint({0.f, 0.5f});
                nameLbl->limitLabelWidth(listW - 118.f, 0.42f, 0.20f);
                nameLbl->setPosition({10.f, info.empty() ? kItemH * 0.5f : kItemH * 0.65f});
                row->addChild(nameLbl, 2);
            }
            if (!info.empty()) {
                if (auto* infoLbl = CCLabelBMFont::create(info.c_str(), "chatFont.fnt")) {
                    infoLbl->setAnchorPoint({0.f, 0.5f});
                    infoLbl->setColor(ui::palette::muted);
                    infoLbl->limitLabelWidth(listW - 118.f, 0.34f, 0.18f);
                    infoLbl->setPosition({10.f, kItemH * 0.28f});
                    row->addChild(infoLbl, 2);
                }
            }
            content->addChild(row, 1);

            if (menu) {
                auto* loadBtn = ui::makeButton(tx("Cargar", "Load"), [weak, path] {
                    auto self = weak.lock();
                    if (!self || !self->m_onLoad) return;
                    auto loader = self->m_onLoad;
                    if (loader(path)) {
                        self->onClose(nullptr);
                    } else {
                        Notification::create(
                            tx("No se pudo cargar el proyecto.", "Could not load project."),
                            NotificationIcon::Error, 3.f)->show();
                    }
                }, ui::Btn::Cyan, 58.f, 0.38f, "bigFont.fnt");
                if (loadBtn) {
                    loadBtn->setPosition({listW - 60.f, rowY + kItemH * 0.5f});
                    menu->addChild(loadBtn);
                }

                auto* delBtn = ui::makeButton("X", [weak, path, name] {
                    PopupManager::get().quickPopup(
                        tx("Borrar proyecto", "Delete project"),
                        fmt::format(fmt::runtime(tx("¿Borrar '{}'?", "Delete '{}'?" )), name).c_str(),
                        tx("Cancelar", "Cancel"),
                        tx("Borrar", "Delete"),
                        [weak, path](FLAlertLayer*, bool yes) {
                            if (!yes) return;
                            auto self = weak.lock();
                            if (!self) return;
                            std::error_code rmEc;
                            std::filesystem::remove(path, rmEc);
                            self->rebuildList();
                        }
                    ).showInstant();
                }, ui::Btn::Red, 22.f, 0.38f, "bigFont.fnt");
                if (delBtn) {
                    delBtn->setPosition({listW - 16.f, rowY + kItemH * 0.5f});
                    menu->addChild(delBtn);
                }
            }
        }
        m_scroll->scrollToTop();
    }

    std::filesystem::path m_dir;
    std::string m_currentName;
    SaveFn m_onSave;
    LoadFn m_onLoad;
    SummaryFn m_summarize;
    ScrollLayer* m_scroll = nullptr;
    Scrollbar* m_scrollbar = nullptr;
    CCLabelBMFont* m_emptyLabel = nullptr;
};

} // namespace

MashupStudioLayer* MashupStudioLayer::create() {
    auto* ret = new MashupStudioLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

void MashupStudioLayer::open() {
    if (auto* layer = MashupStudioLayer::create()) {
        geode::pushSceneWithLayer(layer);
    }
}

bool MashupStudioLayer::init() {
    if (!CCLayer::init()) return false;
    setKeypadEnabled(true);
    setMouseEnabled(true);
    setTouchEnabled(true);
    setTouchMode(kCCTouchesOneByOne);
    setID("mashup-studio-layer"_spr);

    m_inspectorTab = static_cast<InspectorTab>(
        std::clamp(Mod::get()->getSavedValue<int>("mashupInspectorTab", 0), 0, 3));

    computeLayout();
    buildBackground();
    buildTopBar();
    buildTimelinePanel();
    buildSourcePanel();
    buildInspectorPanel();

    loadDraft();
    MenuMusicLibrary::get().load();
    rebuildLibraryRows();
    rebuildSourceList();
    setInspectorTab(static_cast<int>(m_inspectorTab));
    redrawTimeline();
    refreshPreviewButton();
    setStatus(tx("Listo.", "Ready."), ui::palette::muted);

    for (auto const& clip : m_project.clips) {
        if (clip.sourceDurationMs <= 0 && !clip.sourcePath.empty()) {
            probeClipDuration(clip.id, clip.sourcePath);
        }
    }

    cleanupPreviewFiles();
    scheduleUpdate();
    return true;
}

void MashupStudioLayer::onExit() {
    m_closing = true;
    stopPreview(false);
    restoreBackgroundMusicAfterPreview();
    if (m_previewHandle) {
        m_previewHandle->cancel();
        m_previewHandle.reset();
    }
    ++m_previewGeneration;
    invalidatePreviewCache();
    cleanupPreviewFiles();
    if (m_draftDirty) writeDraftInline();

    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    CCLayer::onExit();
}

void MashupStudioLayer::cleanup() {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    m_stepButtons.clear();
    m_heldStepIndex = -1;
    CCLayer::cleanup();
}

void MashupStudioLayer::update(float dt) {
    if (m_closing) return;

    kit::stepWheelScroll(m_sourceScroll, m_sourceScrollTargetY, m_sourceScrollTargetSet, dt);

    // Hold-to-repeat with acceleration on inspector -/+ buttons
    if (!kit::hasPopupAbove(this)) {
        int found = -1;
        for (std::size_t i = 0; i < m_stepButtons.size(); ++i) {
            auto const& sb = m_stepButtons[i];
            if (sb.btn && sb.btn->isSelected() && sb.btn->isEnabled() && sb.btn->isVisible()) {
                found = static_cast<int>(i);
                break;
            }
        }
        if (found != m_heldStepIndex) {
            m_heldStepIndex = found;
            m_holdElapsed = 0.f;
            m_holdRepeatTimer = 0.f;
        } else if (m_heldStepIndex >= 0 && m_heldStepIndex < static_cast<int>(m_stepButtons.size())) {
            m_holdElapsed += dt;
            if (m_holdElapsed >= 0.38f) {
                m_holdRepeatTimer += dt;
                if (m_holdRepeatTimer >= 0.08f) {
                    m_holdRepeatTimer = 0.f;
                    auto const sb = m_stepButtons[static_cast<std::size_t>(m_heldStepIndex)];
                    int const mult = m_holdElapsed >= 1.2f ? 4 : 1;
                    bool const firstRepeat = !m_suppressNextStepClick;
                    m_suppressNextStepClick = true;
                    if (firstRepeat) pushUndoState();
                    adjustParam(sb.param, sb.dir * mult);
                }
            }
        }
    } else if (m_heldStepIndex != -1) {
        m_heldStepIndex = -1;
        m_holdElapsed = 0.f;
        m_holdRepeatTimer = 0.f;
    }

    if (m_draftDirty) {
        m_draftSaveTimer -= dt;
        if (m_draftSaveTimer <= 0.f) saveDraftNow();
    }

    if (m_previewState == PreviewState::Playing && m_previewChannel) {
        bool playing = false;
        if (m_previewChannel->isPlaying(&playing) == FMOD_OK && playing) {
            unsigned int pos = 0;
            if (m_previewChannel->getPosition(&pos, FMOD_TIMEUNIT_MS) == FMOD_OK) {
                m_playheadMs = static_cast<int>(pos);
                redrawPlayhead();
            }
        } else {
            if (m_loopPreview && !m_previewCachePath.empty() &&
                regularFileExists(paimon::paths::fromUtf8(m_previewCachePath))) {
                std::string const cached = m_previewCachePath;
                if (m_previewChannel) {
                    m_previewChannel->stop();
                    m_previewChannel = nullptr;
                }
                if (m_previewSound) {
                    m_previewSound->release();
                    m_previewSound = nullptr;
                }
                if (!playCachedPreviewFile(cached, 0)) {
                    stopPreview(true);
                }
            } else {
                stopPreview(true);
            }
        }
    }
}

void MashupStudioLayer::keyDown(enumKeyCodes key, double timestamp) {
    if (m_closing || kit::hasPopupAbove(this)) {
        CCLayer::keyDown(key, timestamp);
        return;
    }
    if (m_searchInput && m_searchInput->isFocused()) {
        CCLayer::keyDown(key, timestamp);
        return;
    }

    auto* kb = CCDirector::get()->getKeyboardDispatcher();
    bool const ctrl = kb && (kb->getControlKeyPressed() || kb->getCommandKeyPressed());
    bool const shift = kb && kb->getShiftKeyPressed();

    if (ctrl && key == KEY_Z) {
        if (shift) onRedo();
        else onUndo();
        return;
    }
    if (ctrl && key == KEY_Y) {
        onRedo();
        return;
    }

    switch (key) {
        case KEY_Space:
            onPreview();
            return;
        case KEY_S:
            if (!ctrl) {
                onClipSplit();
                return;
            }
            break;
        case KEY_M:
            onClipMute();
            return;
        case KEY_L:
            toggleLoopPreview();
            return;
        case KEY_G:
            toggleSnap();
            return;
        case KEY_Delete:
        case KEY_Backspace:
            onClipDelete();
            return;
        default:
            break;
    }

    CCLayer::keyDown(key, timestamp);
}

void MashupStudioLayer::registerWithTouchDispatcher() {
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -125, true);
}

void MashupStudioLayer::keyBackClicked() {
    if (m_closing) return;
    m_closing = true;
    CCDirector::get()->popSceneWithTransition(0.30f, PopTransition::kPopTransitionFade);
}

void MashupStudioLayer::computeLayout() {
    m_winSize = CCDirector::get()->getWinSize();
    constexpr float kPad = 6.f;
    constexpr float kGap = 5.f;
    constexpr float kTopH = 30.f;

    m_topRect = CCRect{
        kPad,
        m_winSize.height - kPad - kTopH,
        m_winSize.width - 2.f * kPad,
        kTopH
    };

    float const bodyTop = m_topRect.getMinY() - kGap;
    float const timelineH = 138.f;
    float const bottomH = std::max(110.f, bodyTop - kPad - timelineH - kGap);

    m_timelinePanelRect = CCRect{
        kPad,
        bodyTop - timelineH,
        m_winSize.width - 2.f * kPad,
        timelineH
    };
    m_timelineCanvasRect = CCRect{
        m_timelinePanelRect.getMinX() + 8.f,
        m_timelinePanelRect.getMinY() + 8.f,
        m_timelinePanelRect.size.width - 16.f,
        timelineH - 32.f
    };

    float const sourceW = std::clamp(m_winSize.width * 0.34f, 166.f, 208.f);
    m_sourcePanelRect = CCRect{kPad, kPad, sourceW, bottomH};
    m_sourceListRect = CCRect{9.f, 27.f, sourceW - 28.f, bottomH - 70.f};

    float const inspX = m_sourcePanelRect.getMaxX() + kGap;
    m_inspectorPanelRect = CCRect{
        inspX,
        kPad,
        m_winSize.width - kPad - inspX,
        bottomH
    };
}

void MashupStudioLayer::buildBackground() {
    if (auto* bg = ui::decorateScene(this, {18, 48, 118}, true)) {
        bg->setID("mashup-gd-bg"_spr);
    }
}

void MashupStudioLayer::buildTopBar() {
    if (auto* frame = makeGDFrame("GJ_square02.png", m_topRect.size, 0.34f)) {
        frame->setPosition(m_topRect.origin);
        frame->setID("mashup-top-frame"_spr);
        this->addChild(frame, 2);
    }

    auto* menu = ui::makeZeroMenu("mashup-top-menu"_spr);
    this->addChild(menu, 10);

    float const cy = m_topRect.getMidY();

    if (auto* back = ui::makeFrameButton("GJ_arrow_01_001.png", 0.54f, [this] { this->keyBackClicked(); })) {
        back->setPosition({m_topRect.getMinX() + 18.f, cy});
        back->setID("mashup-back-btn"_spr);
        menu->addChild(back);
    }
    if (auto* musicIcon = makeGDIcon("GJ_musicIcon_001.png", 13.f, ui::palette::gold)) {
        musicIcon->setPosition({m_topRect.getMinX() + 36.f, cy});
        this->addChild(musicIcon, 5);
    }
    if (auto* title = CCLabelBMFont::create("MASHUP STUDIO", "goldFont.fnt")) {
        title->setAnchorPoint({0.f, 0.5f});
        title->limitLabelWidth(116.f, 0.45f, 0.22f);
        title->setPosition({m_topRect.getMinX() + 46.f, cy + 0.5f});
        this->addChild(title, 5);
    }

    std::string help = paimon::loc::isSpanish()
        ? "<cj>1.</c> <cg>Fuentes</c>: desplaza la lista con la rueda o barra y pulsa una cancion, <cy>Archivo</c> o <cy>Actual</c> para agregar un clip.\n"
          "<cj>2.</c> <co>Linea de tiempo</c>: arrastra un clip para moverlo (con ajuste magnetico <cb>Snap</c>); los bordes recortan Inicio/Duracion respetando la velocidad. Pulsa la regla para mover el cabezal y usa <cb>+ / - / Fit</c>, <cb>Loop</c> y <cb>Undo/Redo</c>.\n"
          "<cj>3.</c> <cy>Herramientas</c>: TIME (atajos: Al cabezal, Tras ant., Cortar, Full), MIX (volumen/paneo/fades, Reset, Crossfade), "
          "FX (tono/EQ/echo/reverb/filtros + <co>Presets</c>) y GLOBAL (volumen master, fade in/out, normalizar, renombrar, secuenciar, balancear y proyectos guardados).\n"
          "<cj>4.</c> <cp>Atajos</c>: Espacio=Probar/Parar, Ctrl+Z/Y=Deshacer/Rehacer, S=Cortar, M=Silencio, L=Loop, G=Snap, Supr=Borrar.\n"
          "<cj>5.</c> Manten pulsado <cy>-/+</c> para repetir rapido; pulsa el valor numerico para restablecerlo.\n\n"
          "El borrador se guarda automaticamente."
        : "<cj>1.</c> <cg>Sources</c>: scroll the library and tap a song, <cy>File</c> or <cy>Current</c> to add a clip.\n"
          "<cj>2.</c> <co>Timeline</c>: drag a clip to move it (with magnetic <cb>Snap</c>); drag edges to trim Start/Length accounting for speed. Click the ruler to scrub and use <cb>+ / - / Fit</c>, <cb>Loop</c> and <cb>Undo/Redo</c>.\n"
          "<cj>3.</c> <cy>Tools</c>: TIME (quick actions: To Playhead, After Prev, Split, Full), MIX (volume/pan/fades, Reset, Crossfade), "
          "FX (pitch/EQ/echo/reverb/filters + <co>Presets</c>) and MASTER (master vol, fade in/out, normalize, rename, sequence, auto-level and saved projects).\n"
          "<cj>4.</c> <cp>Shortcuts</c>: Space=Preview/Stop, Ctrl+Z/Y=Undo/Redo, S=Split, M=Mute, L=Loop, G=Snap, Del=Delete.\n"
          "<cj>5.</c> Hold <cy>-/+</c> to repeat quickly; tap a parameter value to reset it.\n\n"
          "Your draft is auto-saved.";

    float rightCursor = m_topRect.getMaxX() - 6.f;
    if (auto* info = ui::makeInfoButton("Mashup Studio", help, 0.52f)) {
        float const w = info->getContentSize().width * std::abs(info->getScaleX());
        info->setPosition({rightCursor - w * 0.5f, cy});
        info->setID("mashup-info-btn"_spr);
        menu->addChild(info);
        rightCursor -= w + 4.f;
    }
    if (auto* clearBtn = ui::makeButton(tx("Limpiar", "Clear"), [this] { this->onClear(); },
            ui::Btn::Red, 50.f, 0.48f, "goldFont.fnt")) {
        clearBtn->setPosition({rightCursor - 25.f, cy});
        clearBtn->setID("mashup-clear-btn"_spr);
        menu->addChild(clearBtn);
        rightCursor -= 54.f;
    }
    m_exportBtn = ui::makeButton(tx("Exportar", "Export"), [this] { this->onExport(); },
        ui::Btn::Green, 62.f, 0.48f, "goldFont.fnt");
    if (m_exportBtn) {
        m_exportBtn->setPosition({rightCursor - 31.f, cy});
        m_exportBtn->setID("mashup-export-btn"_spr);
        menu->addChild(m_exportBtn);
        rightCursor -= 66.f;
    }
    m_previewBtn = ui::makeButton(tx("Probar", "Preview"), [this] { this->onPreview(); },
        ui::Btn::Cyan, 64.f, 0.48f, "goldFont.fnt");
    if (m_previewBtn) {
        m_previewBtn->setPosition({rightCursor - 32.f, cy});
        m_previewBtn->setID("mashup-preview-btn"_spr);
        menu->addChild(m_previewBtn);
        rightCursor -= 68.f;
    }

    float const statusLeft = m_topRect.getMinX() + 166.f;
    float const statusRight = rightCursor - 2.f;
    float const statusW = std::max(60.f, statusRight - statusLeft);
    m_statusMaxW = std::max(44.f, statusW - 10.f);

    if (auto* statusBg = ui::makeInset({statusW, 18.f}, 115, {8, 16, 36})) {
        statusBg->setPosition({statusLeft, cy - 9.f});
        this->addChild(statusBg, 3);
    }
    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_statusLabel) {
        m_statusLabel->setScale(0.36f);
        m_statusLabel->setAnchorPoint({0.5f, 0.5f});
        m_statusLabel->setPosition({statusLeft + statusW * 0.5f, cy});
        m_statusLabel->setColor(ui::palette::muted);
        m_statusLabel->setID("mashup-status"_spr);
        this->addChild(m_statusLabel, 5);
    }
}

void MashupStudioLayer::buildTimelinePanel() {
    if (auto* frame = makeGDFrame("GJ_square02.png", m_timelinePanelRect.size, 0.48f)) {
        frame->setPosition(m_timelinePanelRect.origin);
        frame->setID("mashup-timeline-frame"_spr);
        this->addChild(frame, 1);
    }

    float const headerY = m_timelinePanelRect.getMaxY() - 14.f;
    float const leftX = m_timelinePanelRect.getMinX() + 10.f;

    if (auto* icon = makeGDIcon("GJ_lengthIcon_001.png", 10.f, ui::palette::gold)) {
        icon->setPosition({leftX + 5.f, headerY});
        this->addChild(icon, 5);
    }
    if (auto* title = CCLabelBMFont::create(tx("LINEA DE TIEMPO", "TIMELINE"), "goldFont.fnt")) {
        title->setAnchorPoint({0.f, 0.5f});
        title->limitLabelWidth(92.f, 0.36f, 0.18f);
        title->setPosition({leftX + 14.f, headerY + 0.5f});
        this->addChild(title, 5);
    }
    m_timelineSummaryLabel = CCLabelBMFont::create("", "bigFont.fnt");
    if (m_timelineSummaryLabel) {
        m_timelineSummaryLabel->setAnchorPoint({0.f, 0.5f});
        m_timelineSummaryLabel->setScale(0.21f);
        m_timelineSummaryLabel->setColor(ui::palette::info);
        m_timelineSummaryLabel->setPosition({leftX + 110.f, headerY});
        m_timelineSummaryLabel->setID("mashup-timeline-summary"_spr);
        this->addChild(m_timelineSummaryLabel, 5);
    }

    auto* headerMenu = ui::makeZeroMenu("mashup-timeline-header-menu"_spr);
    this->addChild(headerMenu, 6);

    float rightX = m_timelinePanelRect.getMaxX() - 10.f;
    m_timelineZoomFitBtn = ui::makeButton("Fit", [this] { this->setTimelineZoom(1.0f); },
        ui::Btn::Blue, 26.f, 0.36f, "bigFont.fnt");
    if (m_timelineZoomFitBtn) {
        m_timelineZoomFitBtn->setPosition({rightX - 13.f, headerY});
        m_timelineZoomFitBtn->setID("mashup-zoom-fit-btn"_spr);
        headerMenu->addChild(m_timelineZoomFitBtn);
        rightX -= 29.f;
    }
    m_timelineZoomInBtn = ui::makeButton("+", [this] { this->setTimelineZoom(m_timelineZoom * 1.5f); },
        ui::Btn::Gray, 16.f, 0.36f, "bigFont.fnt");
    if (m_timelineZoomInBtn) {
        m_timelineZoomInBtn->setPosition({rightX - 8.f, headerY});
        m_timelineZoomInBtn->setID("mashup-zoom-in-btn"_spr);
        headerMenu->addChild(m_timelineZoomInBtn);
        rightX -= 19.f;
    }
    m_timelineZoomLabel = CCLabelBMFont::create("1.0x", "bigFont.fnt");
    if (m_timelineZoomLabel) {
        m_timelineZoomLabel->setScale(0.22f);
        m_timelineZoomLabel->setColor(ui::palette::text);
        m_timelineZoomLabel->setPosition({rightX - 13.f, headerY});
        this->addChild(m_timelineZoomLabel, 5);
        rightX -= 28.f;
    }
    m_timelineZoomOutBtn = ui::makeButton("-", [this] { this->setTimelineZoom(m_timelineZoom / 1.5f); },
        ui::Btn::Gray, 16.f, 0.36f, "bigFont.fnt");
    if (m_timelineZoomOutBtn) {
        m_timelineZoomOutBtn->setPosition({rightX - 8.f, headerY});
        m_timelineZoomOutBtn->setID("mashup-zoom-out-btn"_spr);
        headerMenu->addChild(m_timelineZoomOutBtn);
        rightX -= 24.f;
    }

    m_timelineDownBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.28f, [this] { this->scrollTimelineRows(1); });
    if (m_timelineDownBtn) {
        m_timelineDownBtn->setRotation(-90.f);
        m_timelineDownBtn->setPosition({rightX - 7.f, headerY});
        m_timelineDownBtn->setID("mashup-rows-down-btn"_spr);
        headerMenu->addChild(m_timelineDownBtn);
        rightX -= 16.f;
    }
    m_timelineUpBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.28f, [this] { this->scrollTimelineRows(-1); });
    if (m_timelineUpBtn) {
        m_timelineUpBtn->setRotation(90.f);
        m_timelineUpBtn->setPosition({rightX - 7.f, headerY});
        m_timelineUpBtn->setID("mashup-rows-up-btn"_spr);
        headerMenu->addChild(m_timelineUpBtn);
        rightX -= 18.f;
    }

    m_snapBtn = ui::makeButton("Snap", [this] { this->toggleSnap(); },
        m_snapEnabled ? ui::Btn::Cyan : ui::Btn::Gray, 32.f, 0.34f, "bigFont.fnt");
    if (m_snapBtn) {
        m_snapBtn->setPosition({rightX - 16.f, headerY});
        m_snapBtn->setID("mashup-snap-btn"_spr);
        headerMenu->addChild(m_snapBtn);
        rightX -= 35.f;
    }

    m_loopBtn = ui::makeButton("Loop", [this] { this->toggleLoopPreview(); },
        m_loopPreview ? ui::Btn::Green : ui::Btn::Gray, 32.f, 0.34f, "bigFont.fnt");
    if (m_loopBtn) {
        m_loopBtn->setPosition({rightX - 16.f, headerY});
        m_loopBtn->setID("mashup-loop-btn"_spr);
        headerMenu->addChild(m_loopBtn);
        rightX -= 36.f;
    }

    if (paimon::SpriteHelper::safeCreateWithFrameName("GJ_redoBtn_001.png")) {
        m_redoBtn = ui::makeFrameButton("GJ_redoBtn_001.png", 0.34f, [this] { this->onRedo(); });
    } else {
        m_redoBtn = ui::makeButton("R", [this] { this->onRedo(); }, ui::Btn::Gray, 16.f, 0.34f, "bigFont.fnt");
    }
    if (m_redoBtn) {
        m_redoBtn->setPosition({rightX - 8.f, headerY});
        m_redoBtn->setID("mashup-redo-btn"_spr);
        headerMenu->addChild(m_redoBtn);
        rightX -= 19.f;
    }

    if (paimon::SpriteHelper::safeCreateWithFrameName("GJ_undoBtn_001.png")) {
        m_undoBtn = ui::makeFrameButton("GJ_undoBtn_001.png", 0.34f, [this] { this->onUndo(); });
    } else {
        m_undoBtn = ui::makeButton("U", [this] { this->onUndo(); }, ui::Btn::Gray, 16.f, 0.34f, "bigFont.fnt");
    }
    if (m_undoBtn) {
        m_undoBtn->setPosition({rightX - 8.f, headerY});
        m_undoBtn->setID("mashup-undo-btn"_spr);
        headerMenu->addChild(m_undoBtn);
        rightX -= 20.f;
    }

    if (m_timelineSummaryLabel) {
        float const summaryMaxW = std::max(24.f, rightX - (leftX + 110.f) - 4.f);
        m_timelineSummaryLabel->limitLabelWidth(summaryMaxW, 0.21f, 0.11f);
    }

    if (auto* inset = ui::makeInset(m_timelineCanvasRect.size, 155, {10, 18, 38})) {
        inset->setPosition(m_timelineCanvasRect.origin);
        inset->setID("mashup-timeline-inset"_spr);
        this->addChild(inset, 2);
    }

    m_timelineRoot = CCNode::create();
    m_timelineRoot->setAnchorPoint({0.f, 0.f});
    m_timelineRoot->setContentSize(m_timelineCanvasRect.size);
    m_timelineRoot->setPosition(m_timelineCanvasRect.origin);
    m_timelineRoot->setID("mashup-timeline-root"_spr);
    this->addChild(m_timelineRoot, 5);

    m_timelineDraw = PaimonDrawNode::create();
    if (m_timelineDraw) {
        m_timelineDraw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        m_timelineDraw->setPosition({0.f, 0.f});
        m_timelineRoot->addChild(m_timelineDraw, 1);
    }

    m_timelineLabels = CCNode::create();
    m_timelineLabels->setPosition({0.f, 0.f});
    m_timelineRoot->addChild(m_timelineLabels, 2);

    m_playheadDraw = PaimonDrawNode::create();
    if (m_playheadDraw) {
        m_playheadDraw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        m_playheadDraw->setPosition({0.f, 0.f});
        m_timelineRoot->addChild(m_playheadDraw, 3);
    }

    m_playheadTimeLabel = CCLabelBMFont::create("", "bigFont.fnt");
    if (m_playheadTimeLabel) {
        m_playheadTimeLabel->setScale(0.20f);
        m_playheadTimeLabel->setColor({255, 210, 235});
        m_playheadTimeLabel->setVisible(false);
        m_playheadTimeLabel->setID("mashup-playhead-time"_spr);
        m_timelineRoot->addChild(m_playheadTimeLabel, 5);
    }

    m_timelineEmptyNode = CCNode::create();
    m_timelineEmptyNode->setPosition({m_timelineCanvasRect.size.width * 0.5f, (m_timelineCanvasRect.size.height - kRulerH) * 0.5f});
    m_timelineRoot->addChild(m_timelineEmptyNode, 4);
    if (auto* emptyIcon = makeGDIcon("GJ_musicIcon_001.png", 18.f, ui::palette::gold)) {
        emptyIcon->setPosition({0.f, 16.f});
        m_timelineEmptyNode->addChild(emptyIcon);
    }
    if (auto* emptyTitle = CCLabelBMFont::create(tx("Sin clips en el mashup", "No clips in mashup"), "goldFont.fnt")) {
        emptyTitle->setScale(0.42f);
        emptyTitle->setPosition({0.f, -2.f});
        m_timelineEmptyNode->addChild(emptyTitle);
    }
    if (auto* emptyHint = CCLabelBMFont::create(
            tx("Pulsa una cancion de Fuentes o importa un archivo para empezar",
               "Tap a song in Sources or import an audio file to get started"), "chatFont.fnt")) {
        emptyHint->setScale(0.36f);
        emptyHint->setColor(ui::palette::muted);
        emptyHint->limitLabelWidth(m_timelineCanvasRect.size.width - 36.f, 0.36f, 0.20f);
        emptyHint->setPosition({0.f, -17.f});
        m_timelineEmptyNode->addChild(emptyHint);
    }

    if (auto* border = makeGDFrame("GJ_square07.png", m_timelineCanvasRect.size, 0.35f, 85)) {
        border->setPosition({0.f, 0.f});
        m_timelineRoot->addChild(border, 6);
    }
}

void MashupStudioLayer::buildSourcePanel() {
    float const sourceW = m_sourcePanelRect.size.width;
    float const sourceH = m_sourcePanelRect.size.height;

    m_sourcePanel = CCNode::create();
    m_sourcePanel->setAnchorPoint({0.f, 0.f});
    m_sourcePanel->setContentSize(m_sourcePanelRect.size);
    m_sourcePanel->setPosition(m_sourcePanelRect.origin);
    m_sourcePanel->setID("mashup-source-panel"_spr);
    this->addChild(m_sourcePanel, 3);

    if (auto* frame = makeGDFrame("GJ_square02.png", m_sourcePanelRect.size, 0.48f)) {
        frame->setPosition({0.f, 0.f});
        m_sourcePanel->addChild(frame, -1);
    }

    float const headerY = sourceH - 13.f;
    if (auto* icon = makeGDIcon("GJ_musicIcon_001.png", 10.f, ui::palette::gold)) {
        icon->setPosition({14.f, headerY});
        m_sourcePanel->addChild(icon, 2);
    }
    if (auto* title = CCLabelBMFont::create(tx("FUENTES", "SOURCES"), "goldFont.fnt")) {
        title->setAnchorPoint({0.f, 0.5f});
        title->limitLabelWidth(sourceW - 58.f, 0.36f, 0.18f);
        title->setPosition({22.f, headerY + 0.5f});
        m_sourcePanel->addChild(title, 2);
    }
    m_sourceCountLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    if (m_sourceCountLabel) {
        m_sourceCountLabel->setAnchorPoint({1.f, 0.5f});
        m_sourceCountLabel->setScale(0.21f);
        m_sourceCountLabel->setColor(ui::palette::info);
        m_sourceCountLabel->setPosition({sourceW - 10.f, headerY});
        m_sourcePanel->addChild(m_sourceCountLabel, 2);
    }

    float const searchY = sourceH - 30.f;
    float const searchW = sourceW - 18.f;
    m_searchInput = geode::TextInput::create(searchW / 0.54f, tx("Buscar cancion...", "Search songs..."), "chatFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(0.54f);
        m_searchInput->setCommonFilter(CommonFilter::Text);
        m_searchInput->setMaxCharCount(40);
        m_searchInput->setPosition({sourceW * 0.5f, searchY});
        m_searchInput->setID("mashup-search-input"_spr);
        m_searchInput->setCallback(ui::safeTextInputCallback<MashupStudioLayer>(this, &MashupStudioLayer::onSearchChanged));
        m_sourcePanel->addChild(m_searchInput, 4);
    }

    auto* menu = ui::makeZeroMenu("mashup-source-menu"_spr);
    m_sourcePanel->addChild(menu, 8);

    m_searchClearBtn = ui::makeFrameButton("GJ_deleteIcon_001.png", 0.36f, [this] { this->onClearSearch(); });
    if (m_searchClearBtn) {
        m_searchClearBtn->setPosition({sourceW - 16.f, searchY});
        m_searchClearBtn->setVisible(false);
        m_searchClearBtn->setID("mashup-search-clear-btn"_spr);
        menu->addChild(m_searchClearBtn);
    }

    float const listX = m_sourceListRect.origin.x;
    float const listY = m_sourceListRect.origin.y;
    float const listW = m_sourceListRect.size.width;
    float const listH = m_sourceListRect.size.height;

    if (auto* wellBg = CCLayerColor::create({16, 30, 62, 255}, listW, listH)) {
        wellBg->setPosition({listX, listY});
        m_sourcePanel->addChild(wellBg, 2);
    }

    m_sourceScroll = ScrollLayer::create({listW, listH}, false, true);
    if (m_sourceScroll) {
        m_sourceScroll->setAnchorPoint({0.f, 0.f});
        m_sourceScroll->setPosition({listX, listY});
        m_sourceScroll->setStealingTouches(true);
        m_sourceScroll->setID("mashup-source-scroll"_spr);
        m_sourcePanel->addChild(m_sourceScroll, 3);
    }

    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({listW, listH});
        borders->setPosition({listX + listW * 0.5f, listY + listH * 0.5f});
        m_sourcePanel->addChild(borders, 5);
    }

    if (m_sourceScroll) {
        m_sourceScrollbar = Scrollbar::create(m_sourceScroll);
        if (m_sourceScrollbar) {
            m_sourceScrollbar->setPosition({listX + listW + 9.f, listY + listH * 0.5f});
            m_sourceScrollbar->setID("mashup-source-scrollbar"_spr);
            m_sourcePanel->addChild(m_sourceScrollbar, 6);
        }
    }

    m_sourceEmptyLabel = CCLabelBMFont::create(tx("Sin resultados", "No results"), "bigFont.fnt");
    if (m_sourceEmptyLabel) {
        m_sourceEmptyLabel->setScale(0.26f);
        m_sourceEmptyLabel->setColor(ui::palette::muted);
        m_sourceEmptyLabel->setPosition({listX + listW * 0.5f, listY + listH * 0.5f});
        m_sourceEmptyLabel->setVisible(false);
        m_sourcePanel->addChild(m_sourceEmptyLabel, 7);
    }

    float const btnW = (sourceW - 22.f) * 0.5f;
    auto* fileBtn = ui::makeButton(tx("Archivo", "File"), [this] { this->importAudioFile(); },
        ui::Btn::Cyan, btnW, 0.44f, "goldFont.fnt");
    if (fileBtn) {
        fileBtn->setID("mashup-import-btn"_spr);
        menu->addChild(fileBtn);
    }
    auto* currentBtn = ui::makeButton(tx("Actual", "Current"), [this] { this->addCurrentTrack(); },
        ui::Btn::Green, btnW, 0.44f, "goldFont.fnt");
    if (currentBtn) {
        currentBtn->setID("mashup-current-btn"_spr);
        menu->addChild(currentBtn);
    }
    ui::layoutButtonRow({fileBtn, currentBtn}, 9.f, sourceW - 9.f, 14.5f, 4.f, ui::RowAlign::Center);
}

void MashupStudioLayer::buildInspectorPanel() {
    float const inspW = m_inspectorPanelRect.size.width;
    float const inspH = m_inspectorPanelRect.size.height;

    m_inspectorRoot = CCNode::create();
    m_inspectorRoot->setAnchorPoint({0.f, 0.f});
    m_inspectorRoot->setContentSize(m_inspectorPanelRect.size);
    m_inspectorRoot->setPosition(m_inspectorPanelRect.origin);
    m_inspectorRoot->setID("mashup-inspector-root"_spr);
    this->addChild(m_inspectorRoot, 3);

    if (auto* frame = makeGDFrame("GJ_square02.png", m_inspectorPanelRect.size, 0.48f)) {
        frame->setPosition({0.f, 0.f});
        m_inspectorRoot->addChild(frame, -1);
    }

    float const headerY = inspH - 14.f;
    auto* gearIcon = makeGDIcon("GJ_optionsBtn02_001.png", 10.5f);
    if (!gearIcon) gearIcon = makeGDIcon("GJ_optionsBtn_001.png", 10.5f);
    if (gearIcon) {
        gearIcon->setPosition({14.f, headerY});
        m_inspectorRoot->addChild(gearIcon, 2);
    }

    m_inspectorTabsMenu = ui::makeZeroMenu("mashup-inspector-tabs"_spr);
    m_inspectorRoot->addChild(m_inspectorTabsMenu, 6);
    float tabsLeftX = inspW - 9.f;
    {
        char const* labels[4] = {"TIME", "MIX", "FX", tx("GLOBAL", "MASTER")};
        float widths[4] = {44.f, 38.f, 34.f, 54.f};
        constexpr float gap = 3.f;
        float total = widths[0] + widths[1] + widths[2] + widths[3] + gap * 3.f;
        float x = inspW - 9.f - total;
        tabsLeftX = x;
        for (int i = 0; i < 4; ++i) {
            auto* btn = ui::makeButton(labels[i], [this, i] { this->setInspectorTab(i); },
                ui::Btn::Gray, widths[i], 0.42f, "bigFont.fnt");
            if (btn) {
                btn->setPosition({x + widths[i] * 0.5f, headerY});
                btn->setID(std::string("mashup-tab-") + std::to_string(i));
                m_inspectorTabsMenu->addChild(btn);
                m_tabItems.push_back(btn);
            }
            x += widths[i] + gap;
        }
    }

    float titleRightX = 22.f;
    float const maxTitleW = std::max(44.f, tabsLeftX - 28.f);
    if (auto* title = CCLabelBMFont::create(tx("HERRAMIENTAS", "CLIP TOOLS"), "goldFont.fnt")) {
        title->setAnchorPoint({0.f, 0.5f});
        title->limitLabelWidth(std::min(94.f, maxTitleW), 0.36f, 0.14f);
        title->setPosition({22.f, headerY + 0.5f});
        m_inspectorRoot->addChild(title, 2);
        titleRightX = 22.f + title->getScaledContentSize().width;
    }

    float const clipLeftX = titleRightX + 6.f;
    m_inspectorClipMaxW = std::max(0.f, tabsLeftX - clipLeftX - 6.f);
    m_inspectorClipLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_inspectorClipLabel) {
        m_inspectorClipLabel->setAnchorPoint({0.f, 0.5f});
        m_inspectorClipLabel->setScale(0.32f);
        m_inspectorClipLabel->setColor(ui::palette::info);
        m_inspectorClipLabel->setPosition({clipLeftX, headerY});
        m_inspectorClipLabel->setVisible(false);
        m_inspectorRoot->addChild(m_inspectorClipLabel, 2);
    }

    if (auto* line = ui::makeDivider(inspW - 18.f, ui::palette::gold, 130)) {
        line->setPosition({inspW * 0.5f, inspH - 25.f});
        m_inspectorRoot->addChild(line, 2);
    }

    float const wellX = 9.f;
    float const wellY = 30.f;
    float const wellW = inspW - 18.f;
    float const wellH = std::max(44.f, inspH - 58.f);

    if (auto* well = ui::makeInset({wellW, wellH}, 115, {10, 18, 38})) {
        well->setPosition({wellX, wellY});
        m_inspectorRoot->addChild(well, 0);
    }
    if (auto* wellBorder = makeGDFrame("GJ_square07.png", {wellW, wellH}, 0.35f, 60)) {
        wellBorder->setPosition({wellX, wellY});
        m_inspectorRoot->addChild(wellBorder, 1);
    }

    m_inspectorParamsRoot = CCNode::create();
    m_inspectorParamsRoot->setPosition({0.f, 0.f});
    m_inspectorRoot->addChild(m_inspectorParamsRoot, 2);
    m_inspectorParamsMenu = ui::makeZeroMenu("mashup-inspector-params"_spr);
    m_inspectorRoot->addChild(m_inspectorParamsMenu, 5);

    m_inspectorHint = CCLabelBMFont::create(
        tx("Selecciona un clip en la linea de tiempo", "Select a clip on the timeline"), "chatFont.fnt");
    if (m_inspectorHint) {
        m_inspectorHint->setScale(0.38f);
        m_inspectorHint->setColor(ui::palette::muted);
        m_inspectorHint->setPosition({wellX + wellW * 0.5f, wellY + wellH * 0.5f});
        m_inspectorHint->limitLabelWidth(wellW - 24.f, 0.38f, 0.20f);
        m_inspectorHint->setVisible(false);
        m_inspectorHint->setID("mashup-inspector-hint"_spr);
        m_inspectorRoot->addChild(m_inspectorHint, 3);
    }

    m_inspectorActionsMenu = ui::makeZeroMenu("mashup-inspector-actions"_spr);
    m_inspectorRoot->addChild(m_inspectorActionsMenu, 6);
    {
        float widths[6] = {54.f, 42.f, 52.f, 50.f, 40.f, 40.f};
        char const* labels[6] = {
            tx("Silencio", "Mute"), "Solo", tx("Duplicar", "Copy"), tx("Borrar", "Delete"),
            tx("Subir", "Up"), tx("Bajar", "Down")
        };
        std::function<void()> callbacks[6] = {
            [this] { this->onClipMute(); },
            [this] { this->onClipSolo(); },
            [this] { this->onClipDuplicate(); },
            [this] { this->onClipDelete(); },
            [this] { this->onClipMoveUp(); },
            [this] { this->onClipMoveDown(); },
        };
        CCMenuItemSpriteExtra** slots[6] = {
            &m_actionMute, &m_actionSolo, &m_actionDuplicate, &m_actionDelete, &m_actionUp, &m_actionDown
        };
        std::vector<CCMenuItem*> rowItems;
        for (int i = 0; i < 6; ++i) {
            auto* btn = ui::makeButton(labels[i], callbacks[i], ui::Btn::Gray, widths[i], 0.42f, "bigFont.fnt");
            if (btn) {
                btn->setID(std::string("mashup-action-") + std::to_string(i));
                m_inspectorActionsMenu->addChild(btn);
                *slots[i] = btn;
                rowItems.push_back(btn);
            }
        }
        ui::layoutButtonRow(rowItems, 10.f, inspW - 10.f, 15.f, 4.f, ui::RowAlign::Center);
    }
}

void MashupStudioLayer::setStatus(std::string const& text, ccColor3B color) {
    if (!m_statusLabel) return;
    m_statusLabel->setString(text.c_str());
    m_statusLabel->setColor(color);
    m_statusLabel->limitLabelWidth(m_statusMaxW, 0.36f, 0.14f);
}

MashupClip* MashupStudioLayer::selectedClip() {
    if (m_selectedClip < 0 || m_selectedClip >= static_cast<int>(m_project.clips.size())) return nullptr;
    return &m_project.clips[static_cast<std::size_t>(m_selectedClip)];
}

MashupClip const* MashupStudioLayer::selectedClip() const {
    if (m_selectedClip < 0 || m_selectedClip >= static_cast<int>(m_project.clips.size())) return nullptr;
    return &m_project.clips[static_cast<std::size_t>(m_selectedClip)];
}

// ---------------------------------------------------------------- sources

void MashupStudioLayer::rebuildLibraryRows() {
    m_libraryRows.clear();
    auto const& tracks = MenuMusicLibrary::get().tracks();
    std::string const query = m_search;
    for (auto const& track : tracks) {
        if (track.audioPath.empty()) continue;
        std::string title = track.displayName.empty() ? stemLabel(track.audioPath) : track.displayName;
        if (!query.empty()) {
            std::string hay = mashupLowerCase(title + " " + track.artist);
            if (hay.find(query) == std::string::npos) continue;
        }
        LibraryRow row;
        row.trackId = track.id;
        row.path = track.audioPath;
        row.title = std::move(title);
        row.artist = track.artist;
        row.durationMs = std::max(0, track.durationMs);
        row.downloaded = track.source == TrackSource::Downloaded || track.source == TrackSource::GeometryDash;
        m_libraryRows.push_back(std::move(row));
    }
    std::sort(m_libraryRows.begin(), m_libraryRows.end(), [](LibraryRow const& a, LibraryRow const& b) {
        return mashupLowerCase(a.title) < mashupLowerCase(b.title);
    });
}

void MashupStudioLayer::onSearchChanged(std::string const& query) {
    m_search = mashupLowerCase(query);
    rebuildLibraryRows();
    rebuildSourceList();
}

void MashupStudioLayer::onClearSearch() {
    if (m_searchInput) {
        m_searchInput->setString("");
    }
    m_search.clear();
    rebuildLibraryRows();
    rebuildSourceList();
}

void MashupStudioLayer::rebuildSourceList() {
    if (!m_sourceScroll || !m_sourceScroll->m_contentLayer) return;

    auto* content = m_sourceScroll->m_contentLayer;
    content->removeAllChildren();
    m_sourceScrollTargetSet = false;

    if (m_sourceCountLabel) {
        m_sourceCountLabel->setString(fmt::format("{}", m_libraryRows.size()).c_str());
    }
    if (m_searchClearBtn) {
        m_searchClearBtn->setVisible(!m_search.empty());
    }
    if (m_sourceEmptyLabel) {
        m_sourceEmptyLabel->setVisible(m_libraryRows.empty());
        m_sourceEmptyLabel->setString(
            m_search.empty()
                ? tx("Biblioteca vacia", "Library empty")
                : tx("Sin resultados", "No results"));
    }

    float const listW = m_sourceListRect.size.width;
    float const listH = m_sourceListRect.size.height;
    float const totalH = std::max(listH, static_cast<float>(m_libraryRows.size()) * kSourceRowH);
    content->setContentSize({listW, totalH});

    auto* menu = ViewportClippedMenu::create(m_sourceScroll);
    if (menu) {
        content->addChild(menu, 4);
    }

    WeakRef<MashupStudioLayer> weak = this;
    for (std::size_t i = 0; i < m_libraryRows.size(); ++i) {
        auto const& row = m_libraryRows[i];
        float const rowY = totalH - static_cast<float>(i + 1) * kSourceRowH;
        ccColor4B const bgCol = (i % 2 == 0)
            ? ccColor4B{22, 40, 82, 255}
            : ccColor4B{30, 52, 102, 255};

        auto* rowNode = CCNode::create();
        rowNode->setAnchorPoint({0.f, 0.f});
        rowNode->setContentSize({listW, kSourceRowH});
        rowNode->setPosition({0.f, rowY});

        if (auto* stripe = CCLayerColor::create(bgCol, listW, kSourceRowH)) {
            rowNode->addChild(stripe, 0);
        }
        if (auto* hairline = CCLayerColor::create({0, 0, 0, 75}, listW, 1.f)) {
            rowNode->addChild(hairline, 1);
        }

        if (auto* icon = makeGDIcon(
                "GJ_musicIcon_001.png",
                9.5f,
                row.downloaded ? ccColor3B{110, 225, 255} : ccColor3B{215, 175, 255})) {
            icon->setPosition({9.f, kSourceRowH * 0.5f});
            rowNode->addChild(icon, 2);
        }

        float rightLimit = listW - 18.f;
        if (auto* plus = makeGDIcon("GJ_plusBtn_001.png", 9.5f)) {
            plus->setPosition({listW - 9.f, kSourceRowH * 0.5f});
            rowNode->addChild(plus, 2);
        }

        if (row.durationMs > 0) {
            std::string const dur = formatDurationShort(row.durationMs);
            if (auto* durLbl = CCLabelBMFont::create(dur.c_str(), "chatFont.fnt")) {
                durLbl->setAnchorPoint({1.f, 0.5f});
                durLbl->setScale(0.28f);
                durLbl->setColor(ui::palette::muted);
                durLbl->setPosition({listW - 17.f, kSourceRowH * 0.5f});
                rowNode->addChild(durLbl, 2);
                rightLimit -= durLbl->getScaledContentSize().width + 4.f;
            }
        }

        float const maxTitleW = std::max(30.f, rightLimit - 17.f);
        if (auto* titleLbl = CCLabelBMFont::create(row.title.c_str(), "chatFont.fnt")) {
            titleLbl->setAnchorPoint({0.f, 0.5f});
            titleLbl->setColor(row.downloaded ? ccColor3B{215, 244, 255} : ccColor3B{245, 240, 255});
            titleLbl->limitLabelWidth(maxTitleW, 0.38f, 0.14f);
            titleLbl->setPosition({17.f, kSourceRowH * 0.5f});
            rowNode->addChild(titleLbl, 2);
        }

        content->addChild(rowNode, 1);

        if (menu) {
            auto* hitNode = CCNode::create();
            hitNode->setContentSize({listW, kSourceRowH});
            LibraryRow captured = row;
            auto* item = CCMenuItemExt::createSpriteExtra(hitNode, [weak, captured](CCMenuItemSpriteExtra*) {
                auto self = weak.lock();
                if (!self || self->m_closing) return;
                self->addClipFromPath(captured.path, captured.title, captured.durationMs);
                self->setStatus(fmt::format("+ {}", captured.title), ui::palette::success);
            });
            if (item) {
                item->m_scaleMultiplier = 1.0f;
                item->setPosition({listW * 0.5f, rowY + kSourceRowH * 0.5f});
                menu->addChild(item);
            }
        }
    }

    m_sourceScroll->scrollToTop();
}

std::string MashupStudioLayer::makeClipId() {
    while (true) {
        ++m_clipCounter;
        std::string id = fmt::format("clip{}", m_clipCounter);
        bool exists = false;
        for (auto const& clip : m_project.clips) {
            if (clip.id == id) { exists = true; break; }
        }
        if (!exists) return id;
    }
}

void MashupStudioLayer::addClipFromPath(std::string const& path, std::string const& title, int durationMs) {
    if (path.empty()) return;
    pushUndoState();
    MashupClip clip;
    clip.id = makeClipId();
    clip.sourcePath = path;
    clip.title = title.empty() ? stemLabel(path) : title;
    clip.sourceDurationMs = std::max(0, durationMs);
    clip.lengthMs = clip.sourceDurationMs;
    clip.offsetMs = 0;
    clip.durationEstimated = false;
    clampMashupClip(clip);
    m_project.clips.push_back(std::move(clip));
    m_selectedClip = static_cast<int>(m_project.clips.size()) - 1;
    ensureRowVisible(m_selectedClip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
    if (m_project.clips[static_cast<std::size_t>(m_selectedClip)].sourceDurationMs <= 0) {
        probeClipDuration(
            m_project.clips[static_cast<std::size_t>(m_selectedClip)].id,
            m_project.clips[static_cast<std::size_t>(m_selectedClip)].sourcePath);
    }
}

void MashupStudioLayer::probeClipDuration(std::string const& clipId, std::string const& path) {
    WeakRef<MashupStudioLayer> weak = this;
    mashupProbeDurationAsync(paimon::paths::fromUtf8(path), [weak, clipId](MashupProbeResult res) {
        auto self = weak.lock();
        if (!self || self->m_closing || paimon::isRuntimeShuttingDown()) return;
        MashupClip* clip = nullptr;
        for (auto& candidate : self->m_project.clips) {
            if (candidate.id == clipId) { clip = &candidate; break; }
        }
        if (!clip || (clip->sourceDurationMs > 0 && !clip->durationEstimated)) return;
        if (res.ok && res.durationMs > 0) {
            bool const wasFull = clip->durationEstimated &&
                (clip->lengthMs == 0 || clip->lengthMs == clip->sourceDurationMs);
            clip->sourceDurationMs = res.durationMs;
            clip->durationEstimated = false;
            if (wasFull || clip->lengthMs <= 0 || clip->lengthMs > res.durationMs) {
                clip->lengthMs = res.durationMs;
            }
        } else if (clip->sourceDurationMs <= 0) {
            clip->sourceDurationMs = 60000;
            clip->lengthMs = 60000;
            clip->durationEstimated = true;
            self->setStatus(tx("No se pudo leer la duracion; usando 60s.", "Could not read duration; using 60s."),
                ui::palette::warning);
        }
        clampMashupClip(*clip);
        self->markDraftDirty();
        self->redrawTimeline();
        self->refreshInspectorValues();
    });
}

void MashupStudioLayer::reprobeEstimatedClips() {
    if (mashupResolveFfmpeg().empty()) return;
    for (auto const& clip : m_project.clips) {
        if ((clip.sourceDurationMs <= 0 || clip.durationEstimated) && !clip.sourcePath.empty()) {
            probeClipDuration(clip.id, clip.sourcePath);
        }
    }
}

void MashupStudioLayer::importAudioFile() {
    WeakRef<MashupStudioLayer> weak = this;
    pt::pickAudio([weak](Result<std::optional<std::filesystem::path>> res) {
        auto self = weak.lock();
        if (!self || self->m_closing) return;
        if (!res) return;
        auto value = res.unwrap();
        if (!value.has_value()) return;
        auto const& path = value.value();
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) {
            self->setStatus(tx("Archivo no encontrado.", "File not found."), ui::palette::danger);
            return;
        }
        std::string utf8 = paimon::paths::toUtf8(path);
        std::string title = paimon::paths::toUtf8(path.stem());
        self->addClipFromPath(utf8, title, 0);
    });
}

void MashupStudioLayer::addCurrentTrack() {
    auto& player = MenuMusicPlayer::get();
    if (auto* track = player.currentTrack()) {
        std::string title = track->displayName.empty() ? stemLabel(track->audioPath) : track->displayName;
        addClipFromPath(track->audioPath, title, track->durationMs);
        return;
    }
    std::string path = resolveActiveMenuMusicPath();
    if (!path.empty()) {
        std::string title = paimon::menuloop::MenuLoopManager::get().getCurrentSongDisplayName();
        if (title.empty()) title = stemLabel(path);
        addClipFromPath(path, title, 0);
        return;
    }
    Notification::create(tx("No hay una cancion activa ahora.", "No track is currently playing."),
        NotificationIcon::Info)->show();
}

// ---------------------------------------------------------------- timeline

double MashupStudioLayer::currentProjectDurationMs() const {
    double endMs = 0.0;
    for (auto const& clip : m_project.clips) {
        endMs = std::max(endMs, mashupClipEndMs(clip));
    }
    return endMs;
}

double MashupStudioLayer::timelineViewSpanMs() const {
    double const total = m_dragMode != DragMode::None ? m_dragFreezeTotalMs : std::max(1000.0, currentProjectDurationMs());
    return std::max(500.0, total / static_cast<double>(std::clamp(m_timelineZoom, kMinZoom, kMaxZoom)));
}

double MashupStudioLayer::timelineViewStartMs() const {
    double const total = m_dragMode != DragMode::None ? m_dragFreezeTotalMs : std::max(1000.0, currentProjectDurationMs());
    double const span = timelineViewSpanMs();
    double const maxStart = std::max(0.0, total - span);
    return std::clamp(m_timelineScrollMs, 0.0, maxStart);
}

float MashupStudioLayer::timelineTrackLeft() const {
    return 4.f;
}

float MashupStudioLayer::timelineTrackRight() const {
    return std::max(timelineTrackLeft() + 20.f, m_timelineCanvasRect.size.width - 10.f);
}

float MashupStudioLayer::timelinePxPerMs() const {
    double const span = timelineViewSpanMs();
    float const trackW = std::max(20.f, timelineTrackRight() - timelineTrackLeft());
    return trackW / static_cast<float>(span);
}

int MashupStudioLayer::timelineRowSlotsVisible() const {
    return kVisibleRows;
}

float MashupStudioLayer::rowCenterY(int slot) const {
    float const contentTop = m_timelineCanvasRect.size.height - kRulerH;
    return contentTop - 3.f - kRowH * 0.5f - static_cast<float>(slot) * kRowStep;
}

bool MashupStudioLayer::timelineBlockBounds(MashupClip const& clip, int, float& x0, float& x1) const {
    float const px = timelinePxPerMs();
    double const viewStart = timelineViewStartMs();
    double const clipStart = static_cast<double>(std::max(0, clip.offsetMs));
    double const clipEnd = clipStart + std::max(1.0, mashupClipEffectiveDurationMs(clip));

    float const rawX0 = timelineTrackLeft() + static_cast<float>(clipStart - viewStart) * px;
    float const rawX1 = timelineTrackLeft() + static_cast<float>(clipEnd - viewStart) * px;
    float const left = timelineTrackLeft();
    float const right = timelineTrackRight();

    if (rawX1 < left || rawX0 > right) return false;

    x0 = std::clamp(rawX0, left, right - 4.f);
    x1 = std::clamp(std::max(rawX1, rawX0 + 8.f), x0 + 4.f, right);
    return true;
}

void MashupStudioLayer::ensureRowVisible(int index) {
    if (index < 0) return;
    int const visible = timelineRowSlotsVisible();
    int const maxOffset = std::max(0, static_cast<int>(m_project.clips.size()) - visible);
    m_timelineRowOffset = std::clamp(m_timelineRowOffset, 0, maxOffset);
    if (index < m_timelineRowOffset) m_timelineRowOffset = index;
    if (index >= m_timelineRowOffset + visible) m_timelineRowOffset = index - visible + 1;
    m_timelineRowOffset = std::clamp(m_timelineRowOffset, 0, maxOffset);
}

void MashupStudioLayer::setTimelineZoom(float zoom) {
    float const nextZoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(nextZoom - m_timelineZoom) < 0.001f) return;

    double const total = std::max(1000.0, currentProjectDurationMs());
    double const anchorMs = (m_playheadMs > 0)
        ? static_cast<double>(m_playheadMs)
        : (timelineViewStartMs() + timelineViewSpanMs() * 0.5);

    double const prevSpan = timelineViewSpanMs();
    double const rel = prevSpan > 1.0 ? std::clamp((anchorMs - timelineViewStartMs()) / prevSpan, 0.0, 1.0) : 0.5;

    m_timelineZoom = nextZoom;
    double const newSpan = std::max(500.0, total / static_cast<double>(m_timelineZoom));
    double const maxStart = std::max(0.0, total - newSpan);
    m_timelineScrollMs = std::clamp(anchorMs - rel * newSpan, 0.0, maxStart);
    redrawTimeline();
}

void MashupStudioLayer::scrollTimelineRows(int delta) {
    int const maxOffset = std::max(0, static_cast<int>(m_project.clips.size()) - timelineRowSlotsVisible());
    int const next = std::clamp(m_timelineRowOffset + delta, 0, maxOffset);
    if (next != m_timelineRowOffset) {
        m_timelineRowOffset = next;
        redrawTimeline();
    } else {
        refreshTimelineHeader();
    }
}

void MashupStudioLayer::refreshTimelineHeader() {
    if (m_timelineSummaryLabel) {
        int const count = static_cast<int>(m_project.clips.size());
        std::string const dur = formatDurationShort(static_cast<int>(std::lround(currentProjectDurationMs())));
        m_timelineSummaryLabel->setString(fmt::format("{} {}  |  {}", count, count == 1 ? "clip" : "clips", dur).c_str());
        float const leftEdge = m_timelineSummaryLabel->getPositionX();
        float const rightEdge = m_undoBtn ? (m_undoBtn->getPositionX() - 14.f) : (leftEdge + 100.f);
        m_timelineSummaryLabel->limitLabelWidth(std::max(24.f, rightEdge - leftEdge), 0.21f, 0.11f);
    }
    if (m_timelineZoomLabel) {
        m_timelineZoomLabel->setString(fmt::format("{:.1f}x", m_timelineZoom).c_str());
    }

    int const maxOffset = std::max(0, static_cast<int>(m_project.clips.size()) - timelineRowSlotsVisible());
    auto styleArrow = [](CCMenuItemSpriteExtra* btn, bool enabled) {
        if (!btn) return;
        btn->setEnabled(enabled);
        btn->setOpacity(enabled ? 255 : 90);
    };
    styleArrow(m_timelineUpBtn, m_timelineRowOffset > 0);
    styleArrow(m_timelineDownBtn, m_timelineRowOffset < maxOffset);
    styleArrow(m_undoBtn, !m_undoStack.empty());
    styleArrow(m_redoBtn, !m_redoStack.empty());

    if (m_loopBtn) {
        updateButtonInPlace(m_loopBtn, "Loop", m_loopPreview ? ui::Btn::Green : ui::Btn::Gray,
            m_loopPreview ? ccColor3B{255, 255, 255} : ui::palette::muted);
    }
    if (m_snapBtn) {
        updateButtonInPlace(m_snapBtn, "Snap", m_snapEnabled ? ui::Btn::Cyan : ui::Btn::Gray,
            m_snapEnabled ? ccColor3B{255, 255, 255} : ui::palette::muted);
    }

    auto styleZoomBtn = [](CCMenuItemSpriteExtra* btn, bool enabled, ui::Btn skin) {
        if (!btn) return;
        btn->setEnabled(enabled);
        updateButtonInPlace(btn, nullptr, enabled ? skin : ui::Btn::Gray,
            enabled ? ccColor3B{255, 255, 255} : ui::palette::dim);
        btn->setOpacity(enabled ? 255 : 130);
    };
    styleZoomBtn(m_timelineZoomOutBtn, m_timelineZoom > kMinZoom + 0.05f, ui::Btn::Gray);
    styleZoomBtn(m_timelineZoomInBtn, m_timelineZoom < kMaxZoom - 0.05f, ui::Btn::Gray);
    styleZoomBtn(m_timelineZoomFitBtn, m_timelineZoom > kMinZoom + 0.05f, ui::Btn::Blue);
}

void MashupStudioLayer::redrawTimeline() {
    if (!m_timelineDraw || !m_timelineLabels) return;
    m_timelineDraw->clear();
    m_timelineLabels->removeAllChildren();

    float const canvasW = m_timelineCanvasRect.size.width;
    float const canvasH = m_timelineCanvasRect.size.height;
    float const contentTop = canvasH - kRulerH;
    float const trackLeft = timelineTrackLeft();
    float const trackRight = timelineTrackRight();

    double const totalMs = m_dragMode != DragMode::None ? m_dragFreezeTotalMs : std::max(1000.0, currentProjectDurationMs());
    double const viewStart = timelineViewStartMs();
    double const viewSpan = timelineViewSpanMs();
    m_timelineScrollMs = viewStart;
    float const px = timelinePxPerMs();

    refreshTimelineHeader();
    if (m_timelineEmptyNode) {
        m_timelineEmptyNode->setVisible(m_project.clips.empty());
    }

    // Ruler background & separator
    m_timelineDraw->drawFilledRect(CCPoint{0.f, contentTop}, CCPoint{canvasW, canvasH}, {0.f, 0.f, 0.f, 0.25f});
    m_timelineDraw->drawSegment(CCPoint{0.f, contentTop}, CCPoint{canvasW, contentTop},
        0.7f, {0.50f, 0.80f, 1.f, 0.30f});

    static constexpr int kTickSteps[] = {
        250, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000
    };
    int tickStep = kTickSteps[sizeof(kTickSteps) / sizeof(kTickSteps[0]) - 1];
    for (int step : kTickSteps) {
        if (static_cast<float>(step) * px >= 44.f) { tickStep = step; break; }
    }
    long long const firstTick = (static_cast<long long>(viewStart) / tickStep) * tickStep;
    long long const lastTick = static_cast<long long>(viewStart + viewSpan) + tickStep;
    for (long long t = firstTick; t <= lastTick; t += tickStep) {
        if (t < static_cast<long long>(viewStart) - tickStep / 2) continue;
        float const x = trackLeft + static_cast<float>(static_cast<double>(t) - viewStart) * px;
        if (x < trackLeft - 1.f || x > trackRight + 1.f) continue;

        m_timelineDraw->drawSegment(CCPoint{x, contentTop}, CCPoint{x, contentTop + 4.f},
            1.0f, {0.75f, 0.90f, 1.f, 0.45f});
        m_timelineDraw->drawSegment(CCPoint{x, kHScrollBarH + 2.f}, CCPoint{x, contentTop},
            0.4f, {1.f, 1.f, 1.f, 0.06f});

        int const sec = static_cast<int>(t / 1000);
        int const tenths = static_cast<int>((t % 1000) / 100);
        std::string tickText = (tickStep < 1000)
            ? fmt::format("{}:{:02}.{}", sec / 60, sec % 60, tenths)
            : fmt::format("{}:{:02}", sec / 60, sec % 60);
        auto* lbl = CCLabelBMFont::create(tickText.c_str(), "chatFont.fnt");
        if (lbl) {
            lbl->setScale(0.28f);
            lbl->setAnchorPoint({0.5f, 0.5f});
            lbl->setColor(ui::palette::muted);
            lbl->setPosition({std::clamp(x, trackLeft + 12.f, trackRight - 12.f), contentTop + 8.5f});
            lbl->limitLabelWidth(40.f, 0.28f, 0.14f);
            m_timelineLabels->addChild(lbl);
        }
    }

    bool const anySolo = mashupProjectHasSolo(m_project);
    int const visible = timelineRowSlotsVisible();
    for (int slot = 0; slot < visible; ++slot) {
        float const cy = rowCenterY(slot);
        ccColor4F const strip = (slot % 2 == 0)
            ? ccColor4F{1.f, 1.f, 1.f, 0.055f}
            : ccColor4F{1.f, 1.f, 1.f, 0.022f};
        m_timelineDraw->drawFilledRect(
            CCPoint{trackLeft - 2.f, cy - kRowH * 0.5f},
            CCPoint{trackRight + 2.f, cy + kRowH * 0.5f}, strip);

        int const idx = m_timelineRowOffset + slot;
        if (idx < 0 || idx >= static_cast<int>(m_project.clips.size())) continue;
        auto const& clip = m_project.clips[static_cast<std::size_t>(idx)];

        float x0 = 0.f, x1 = 0.f;
        if (!timelineBlockBounds(clip, slot, x0, x1)) continue;

        bool const audible = mashupClipAudible(clip, m_project);
        bool const selected = idx == m_selectedClip;
        ccColor4F col = clipColor(idx);
        if (clip.muted) {
            col = {0.42f, 0.44f, 0.50f, 0.65f};
        } else if (anySolo && !clip.solo) {
            col.a = 0.30f;
        }
        float const top = cy + kRowH * 0.5f - 1.5f;
        float const bottom = cy - kRowH * 0.5f + 1.5f;

        m_timelineDraw->drawFilledRect(CCPoint{x0, bottom}, CCPoint{x1, top}, col);
        m_timelineDraw->drawFilledRect(CCPoint{x0, top - 2.f}, CCPoint{x1, top}, {1.f, 1.f, 1.f, 0.22f});

        // Volume level indicator line
        float const volRatio = std::clamp(clip.volume * 0.5f, 0.f, 1.f);
        float const volY = bottom + (top - bottom) * volRatio;
        m_timelineDraw->drawSegment(CCPoint{x0 + 1.f, volY}, CCPoint{x1 - 1.f, volY},
            0.7f, {1.f, 1.f, 1.f, 0.30f});

        // Fade In / Fade Out corner ramps
        double const effMs = std::max(1.0, mashupClipEffectiveDurationMs(clip));
        float const blockW = x1 - x0;
        if (clip.fadeInMs > 10 && blockW > 6.f) {
            float const fadeW = std::clamp(static_cast<float>(clip.fadeInMs / effMs) * blockW, 2.f, blockW);
            m_timelineDraw->drawTriangle(
                CCPoint{x0, bottom}, CCPoint{x0, top}, CCPoint{x0 + fadeW, top},
                {0.f, 0.f, 0.f, 0.38f});
        }
        if (clip.fadeOutMs > 10 && blockW > 6.f) {
            float const fadeW = std::clamp(static_cast<float>(clip.fadeOutMs / effMs) * blockW, 2.f, blockW);
            m_timelineDraw->drawTriangle(
                CCPoint{x1 - fadeW, top}, CCPoint{x1, top}, CCPoint{x1, bottom},
                {0.f, 0.f, 0.f, 0.38f});
        }

        if (selected) {
            m_timelineDraw->drawRectOutline(CCPoint{x0 - 1.f, bottom - 1.f}, CCPoint{x1 + 1.f, top + 1.f},
                1.5f, {1.f, 0.88f, 0.35f, 0.98f});
            m_timelineDraw->drawFilledRect(CCPoint{x0 - 1.5f, bottom - 2.f}, CCPoint{x0 + 2.5f, top + 2.f},
                {1.f, 0.92f, 0.45f, 0.98f});
            m_timelineDraw->drawFilledRect(CCPoint{x1 - 2.5f, bottom - 2.f}, CCPoint{x1 + 1.5f, top + 2.f},
                {1.f, 0.92f, 0.45f, 0.98f});
        } else {
            m_timelineDraw->drawRectOutline(CCPoint{x0, bottom}, CCPoint{x1, top},
                1.0f, {0.f, 0.f, 0.f, 0.45f});
        }

        bool const hasFx = clip.reverb || clip.echoMs >= 20 || clip.lowPassHz > 0 ||
            clip.highPassHz > 0 || std::abs(clip.pitchSemitones) > 0.01f;

        if (x1 - x0 > 22.f) {
            std::string badge;
            if (clip.muted) badge += "[M] ";
            else if (clip.solo) badge += "[S] ";
            if (hasFx) badge += "[FX] ";
            if (clip.durationEstimated) badge += "[?] ";
            std::string labelText = fmt::format("#{} {}{}",
                idx + 1, badge, clip.title.empty() ? stemLabel(clip.sourcePath) : clip.title);
            auto* label = CCLabelBMFont::create(labelText.c_str(), "chatFont.fnt");
            if (label) {
                label->setAnchorPoint({0.f, 0.5f});
                label->setColor(audible ? ccColor3B{255, 255, 255} : ccColor3B{200, 200, 212});
                label->limitLabelWidth(x1 - x0 - 8.f, 0.34f, 0.14f);
                label->setPosition({x0 + 4.f, cy});
                m_timelineLabels->addChild(label);
            }
        }
    }

    // Vertical magnetic snap guide line during drag
    if (m_snapGuideMs >= 0 && m_dragMode == DragMode::Move) {
        double const gm = static_cast<double>(m_snapGuideMs);
        if (gm >= viewStart && gm <= viewStart + viewSpan) {
            float const gx = std::clamp(
                trackLeft + static_cast<float>(gm - viewStart) * px,
                trackLeft, trackRight);
            m_timelineDraw->drawSegment(CCPoint{gx, kHScrollBarH + 2.f}, CCPoint{gx, contentTop},
                1.2f, {0.35f, 0.95f, 1.f, 0.92f});
        }
    }

    // Vertical scrollbar
    int const total = static_cast<int>(m_project.clips.size());
    float const vBarBottom = kHScrollBarH + 3.f;
    float const vBarTop = contentTop - 2.f;
    float const vBarH = std::max(12.f, vBarTop - vBarBottom);
    if (total > visible) {
        float const barX0 = canvasW - 7.5f;
        float const barX1 = canvasW - 2.5f;
        m_timelineDraw->drawFilledRect(CCPoint{barX0, vBarBottom}, CCPoint{barX1, vBarTop},
            {0.f, 0.f, 0.f, 0.35f});
        float const thumbH = std::max(12.f, vBarH * static_cast<float>(visible) / static_cast<float>(total));
        int const maxOffset = total - visible;
        float const ratio = maxOffset > 0 ? static_cast<float>(m_timelineRowOffset) / static_cast<float>(maxOffset) : 0.f;
        float const thumbBottom = vBarBottom + (vBarH - thumbH) * (1.f - ratio);
        m_timelineDraw->drawFilledRect(CCPoint{barX0, thumbBottom}, CCPoint{barX1, thumbBottom + thumbH},
            {0.45f, 0.85f, 1.f, 0.85f});
    }

    // Horizontal pan bar when zoomed in
    if (m_timelineZoom > kMinZoom + 0.05f && totalMs > viewSpan + 1.0) {
        float const hBarY0 = 1.5f;
        float const hBarY1 = kHScrollBarH;
        m_timelineDraw->drawFilledRect(CCPoint{trackLeft, hBarY0}, CCPoint{trackRight, hBarY1},
            {0.f, 0.f, 0.f, 0.35f});
        float const hBarW = trackRight - trackLeft;
        float const thumbW = std::max(18.f, hBarW * static_cast<float>(viewSpan / totalMs));
        double const maxStart = std::max(1.0, totalMs - viewSpan);
        float const ratio = static_cast<float>(std::clamp(viewStart / maxStart, 0.0, 1.0));
        float const thumbX0 = trackLeft + (hBarW - thumbW) * ratio;
        m_timelineDraw->drawFilledRect(CCPoint{thumbX0, hBarY0}, CCPoint{thumbX0 + thumbW, hBarY1},
            {1.f, 0.84f, 0.32f, 0.85f});
    }

    redrawPlayhead();
}

void MashupStudioLayer::redrawPlayhead() {
    if (!m_playheadDraw) return;
    m_playheadDraw->clear();
    if (m_playheadMs <= 0 && m_previewState != PreviewState::Playing) {
        if (m_playheadTimeLabel) m_playheadTimeLabel->setVisible(false);
        return;
    }

    float const contentTop = m_timelineCanvasRect.size.height - kRulerH;
    float const px = timelinePxPerMs();
    double const viewStart = timelineViewStartMs();
    double const viewSpan = timelineViewSpanMs();
    double const posMs = static_cast<double>(std::max(0, m_playheadMs));
    if (posMs < viewStart || posMs > viewStart + viewSpan) {
        if (m_playheadTimeLabel) m_playheadTimeLabel->setVisible(false);
        return;
    }

    float const left = timelineTrackLeft();
    float const right = timelineTrackRight();
    float const x = std::clamp(left + static_cast<float>(posMs - viewStart) * px, left, right);
    m_playheadDraw->drawSegment(CCPoint{x, kHScrollBarH + 2.f}, CCPoint{x, contentTop},
        1.5f, {1.f, 0.45f, 0.75f, 1.f});
    m_playheadDraw->drawFilledCircle(CCPoint{x, contentTop}, 3.f, {1.f, 0.75f, 0.90f, 1.f}, 12);

    if (m_playheadTimeLabel) {
        float const pillX = std::clamp(x, left + 18.f, right - 18.f);
        m_playheadDraw->drawFilledRect(
            CCPoint{pillX - 17.f, contentTop + 2.f},
            CCPoint{pillX + 17.f, contentTop + kRulerH - 1.f},
            {0.62f, 0.14f, 0.36f, 0.94f});
        m_playheadDraw->drawRectOutline(
            CCPoint{pillX - 17.f, contentTop + 2.f},
            CCPoint{pillX + 17.f, contentTop + kRulerH - 1.f},
            0.8f, {1.f, 0.70f, 0.88f, 0.90f});
        m_playheadTimeLabel->setString(formatDurationPrecise(m_playheadMs).c_str());
        m_playheadTimeLabel->limitLabelWidth(30.f, 0.20f, 0.11f);
        m_playheadTimeLabel->setPosition({pillX, contentTop + kRulerH * 0.5f + 0.5f});
        m_playheadTimeLabel->setVisible(true);
    }
}

void MashupStudioLayer::seekPlayheadFromCanvasX(float canvasX) {
    float const left = timelineTrackLeft();
    float const right = timelineTrackRight();
    float const px = timelinePxPerMs();
    double const clampedX = static_cast<double>(std::clamp(canvasX, left, right) - left);
    double const ms = timelineViewStartMs() + clampedX / static_cast<double>(std::max(0.0001f, px));
    double const total = std::max(0.0, currentProjectDurationMs());
    m_playheadMs = static_cast<int>(std::clamp(std::lround(ms), 0L, static_cast<long>(std::lround(total))));
    redrawPlayhead();
    if (m_previewState == PreviewState::Playing && m_previewChannel) {
        m_previewChannel->setPosition(static_cast<unsigned int>(m_playheadMs), FMOD_TIMEUNIT_MS);
    }
}

void MashupStudioLayer::scrollTimelineFromVScrollbarY(float canvasY) {
    int const total = static_cast<int>(m_project.clips.size());
    int const visible = timelineRowSlotsVisible();
    if (total <= visible) return;

    float const contentTop = m_timelineCanvasRect.size.height - kRulerH;
    float const vBarBottom = kHScrollBarH + 3.f;
    float const vBarTop = contentTop - 2.f;
    float const ratioFromTop = std::clamp((vBarTop - canvasY) / std::max(1.f, vBarTop - vBarBottom), 0.f, 1.f);
    int const maxOffset = total - visible;
    int const next = std::clamp(static_cast<int>(std::lround(ratioFromTop * static_cast<float>(maxOffset))), 0, maxOffset);
    if (next != m_timelineRowOffset) {
        m_timelineRowOffset = next;
        redrawTimeline();
    }
}

void MashupStudioLayer::scrollTimelineFromHScrollbarX(float canvasX) {
    double const totalMs = std::max(1000.0, currentProjectDurationMs());
    double const viewSpan = timelineViewSpanMs();
    if (totalMs <= viewSpan + 1.0) return;

    float const left = timelineTrackLeft();
    float const right = timelineTrackRight();
    float const ratio = std::clamp((canvasX - left) / std::max(1.f, right - left), 0.f, 1.f);
    m_timelineScrollMs = static_cast<double>(ratio) * (totalMs - viewSpan);
    redrawTimeline();
}

void MashupStudioLayer::selectClip(int index) {
    int const clamped = (index >= 0 && index < static_cast<int>(m_project.clips.size())) ? index : -1;
    m_selectedClip = clamped;
    if (clamped >= 0) ensureRowVisible(clamped);
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
}

bool MashupStudioLayer::scrollWheel(float vertical, float horizontal) {
    if (m_closing || kit::hasPopupAbove(this)) return false;

    if (kit::queueWheelScroll(m_sourceScroll, vertical, horizontal, m_sourceScrollTargetY, m_sourceScrollTargetSet)) {
        return true;
    }

    auto const mouse = this->convertToNodeSpace(geode::cocos::getMousePos());
    if (m_sourcePanelRect.containsPoint(mouse) && m_sourceScroll && m_sourceScroll->m_contentLayer) {
        if (std::abs(vertical) > 0.001f) {
            auto* content = m_sourceScroll->m_contentLayer;
            float const minY = std::min(0.f, m_sourceScroll->getContentSize().height - content->getContentSize().height);
            if (!m_sourceScrollTargetSet) m_sourceScrollTargetY = content->getPositionY();
            m_sourceScrollTargetY = std::clamp(m_sourceScrollTargetY + vertical, minY, 0.f);
            m_sourceScrollTargetSet = true;
        }
        return true;
    }

    if (m_timelinePanelRect.containsPoint(mouse)) {
        if (std::abs(horizontal) > 0.001f && m_timelineZoom > kMinZoom + 0.05f) {
            double const total = std::max(1000.0, currentProjectDurationMs());
            double const span = timelineViewSpanMs();
            double const maxStart = std::max(0.0, total - span);
            m_timelineScrollMs = std::clamp(m_timelineScrollMs + static_cast<double>(horizontal) * (span * 0.008), 0.0, maxStart);
            redrawTimeline();
        }
        if (std::abs(vertical) > 0.001f) {
            m_timelineScrollAccum += vertical;
            constexpr float kStepPx = 20.f;
            int step = 0;
            while (m_timelineScrollAccum >= kStepPx) {
                ++step;
                m_timelineScrollAccum -= kStepPx;
            }
            while (m_timelineScrollAccum <= -kStepPx) {
                --step;
                m_timelineScrollAccum += kStepPx;
            }
            if (step != 0) {
                int const maxOffset = std::max(0, static_cast<int>(m_project.clips.size()) - timelineRowSlotsVisible());
                int const next = std::clamp(m_timelineRowOffset + step, 0, maxOffset);
                if (next != m_timelineRowOffset) {
                    m_timelineRowOffset = next;
                    redrawTimeline();
                } else {
                    m_timelineScrollAccum = 0.f;
                }
            }
        }
        return true;
    }

    return CCLayer::scrollWheel(vertical, horizontal);
}

bool MashupStudioLayer::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (m_closing || kit::hasPopupAbove(this)) return false;
    CCPoint const p = this->convertTouchToNodeSpace(touch);
    if (!m_timelineCanvasRect.containsPoint(p)) return false;

    CCPoint const tl{p.x - m_timelineCanvasRect.origin.x, p.y - m_timelineCanvasRect.origin.y};
    float const canvasW = m_timelineCanvasRect.size.width;
    float const canvasH = m_timelineCanvasRect.size.height;
    float const contentTop = canvasH - kRulerH;

    // Vertical scrollbar drag
    if (static_cast<int>(m_project.clips.size()) > timelineRowSlotsVisible() &&
        tl.x >= canvasW - 10.f && tl.y <= contentTop) {
        m_dragMode = DragMode::TimelineVScroll;
        scrollTimelineFromVScrollbarY(tl.y);
        return true;
    }

    // Horizontal scrollbar drag when zoomed
    if (m_timelineZoom > kMinZoom + 0.05f &&
        tl.y <= kHScrollBarH + 2.f &&
        tl.x >= timelineTrackLeft() && tl.x <= timelineTrackRight()) {
        m_dragMode = DragMode::TimelineHScroll;
        scrollTimelineFromHScrollbarX(tl.x);
        return true;
    }

    // Ruler scrub
    if (tl.y > contentTop) {
        m_dragMode = DragMode::Scrub;
        seekPlayheadFromCanvasX(tl.x);
        return true;
    }

    // Clip selection / drag / trim
    int const slot = static_cast<int>(std::floor((rowCenterY(0) - tl.y + kRowStep * 0.5f) / kRowStep));
    if (slot >= 0 && slot < timelineRowSlotsVisible()) {
        float const cy = rowCenterY(slot);
        if (std::abs(tl.y - cy) <= kRowH * 0.5f) {
            int const idx = m_timelineRowOffset + slot;
            if (idx >= 0 && idx < static_cast<int>(m_project.clips.size())) {
                auto const& clip = m_project.clips[static_cast<std::size_t>(idx)];
                float x0 = 0.f, x1 = 0.f;
                if (timelineBlockBounds(clip, slot, x0, x1) && tl.x >= x0 - 3.f && tl.x <= x1 + 3.f) {
                    if (m_selectedClip != idx) selectClip(idx);
                    float const px = timelinePxPerMs();
                    m_dragMode = DragMode::Move;
                    float const width = x1 - x0;
                    if (width > 18.f && std::abs(tl.x - x0) <= 7.f) {
                        m_dragMode = DragMode::TrimStart;
                    } else if (width > 18.f && std::abs(tl.x - x1) <= 7.f) {
                        m_dragMode = DragMode::TrimEnd;
                    }
                    m_dragClip = idx;
                    m_dragUndoPushed = false;
                    m_snapGuideMs = -1;
                    m_dragTouchStartX = tl.x;
                    m_dragPxPerMs = px;
                    m_dragFreezeTotalMs = std::max(1000.0, currentProjectDurationMs());
                    auto const& dragClip = m_project.clips[static_cast<std::size_t>(idx)];
                    m_dragInitOffsetMs = dragClip.offsetMs;
                    m_dragInitTrimStartMs = dragClip.trimStartMs;
                    m_dragInitLengthMs = mashupClipLengthMs(dragClip);
                    return true;
                }
            }
            if (m_selectedClip != -1) selectClip(-1);
            return true;
        }
    }

    return true;
}

void MashupStudioLayer::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (m_dragMode == DragMode::None) return;
    CCPoint const p = this->convertTouchToNodeSpace(touch);
    CCPoint const tl{p.x - m_timelineCanvasRect.origin.x, p.y - m_timelineCanvasRect.origin.y};

    if (m_dragMode == DragMode::Scrub) {
        seekPlayheadFromCanvasX(tl.x);
        return;
    }
    if (m_dragMode == DragMode::TimelineVScroll) {
        scrollTimelineFromVScrollbarY(tl.y);
        return;
    }
    if (m_dragMode == DragMode::TimelineHScroll) {
        scrollTimelineFromHScrollbarX(tl.x);
        return;
    }

    if (m_dragClip < 0 || m_dragClip >= static_cast<int>(m_project.clips.size())) {
        m_dragMode = DragMode::None;
        m_snapGuideMs = -1;
        return;
    }
    if (!m_dragUndoPushed) {
        pushUndoState();
        m_dragUndoPushed = true;
    }
    float const dxPx = tl.x - m_dragTouchStartX;
    float const px = m_dragPxPerMs > 0.0001f ? m_dragPxPerMs : timelinePxPerMs();
    int const deltaMs = static_cast<int>(std::lround(dxPx / px));

    auto& clip = m_project.clips[static_cast<std::size_t>(m_dragClip)];
    double const speed = std::clamp(static_cast<double>(clip.speed),
        static_cast<double>(kMashupMinSpeed), static_cast<double>(kMashupMaxSpeed));
    m_snapGuideMs = -1;
    switch (m_dragMode) {
        case DragMode::Move: {
            int const rawOffset = std::clamp(m_dragInitOffsetMs + deltaMs, 0, kMashupMaxTimelineMs);
            if (m_snapEnabled) {
                int const toleranceMs = std::max(50, static_cast<int>(std::lround(6.f / px)));
                clip.offsetMs = mashupSnapOffsetMs(
                    m_project, m_dragClip, rawOffset, m_playheadMs, 500, toleranceMs, &m_snapGuideMs);
            } else {
                clip.offsetMs = rawOffset;
            }
            break;
        }
        case DragMode::TrimStart: {
            int const deltaSourceMs = static_cast<int>(std::lround(static_cast<double>(deltaMs) * speed));
            int const initLen = std::max(kMashupMinClipMs, m_dragInitLengthMs);
            int const currentEnd = m_dragInitTrimStartMs + initLen;
            int const maxEnd = clip.sourceDurationMs > 0 ? std::min(currentEnd, clip.sourceDurationMs) : currentEnd;
            int const maxStart = std::max(0, maxEnd - kMashupMinClipMs);
            int const minStartFromOffset = std::max(
                0,
                m_dragInitTrimStartMs - static_cast<int>(std::floor(static_cast<double>(m_dragInitOffsetMs) * speed)));
            int const newStart = std::clamp(m_dragInitTrimStartMs + deltaSourceMs, minStartFromOffset, maxStart);
            int const appliedSourceDelta = newStart - m_dragInitTrimStartMs;
            int const appliedTimelineDelta = static_cast<int>(std::lround(static_cast<double>(appliedSourceDelta) / speed));
            clip.trimStartMs = newStart;
            clip.lengthMs = std::max(kMashupMinClipMs, maxEnd - newStart);
            clip.offsetMs = std::clamp(m_dragInitOffsetMs + appliedTimelineDelta, 0, kMashupMaxTimelineMs);
            break;
        }
        case DragMode::TrimEnd: {
            int const deltaSourceMs = static_cast<int>(std::lround(static_cast<double>(deltaMs) * speed));
            int const maxLen = clip.sourceDurationMs > 0
                ? std::max(kMashupMinClipMs, clip.sourceDurationMs - clip.trimStartMs)
                : kMashupMaxTimelineMs;
            clip.lengthMs = std::clamp(m_dragInitLengthMs + deltaSourceMs, kMashupMinClipMs, maxLen);
            break;
        }
        default:
            break;
    }
    clampMashupClip(clip);
    markDraftDirty();
    redrawTimeline();
    setStatus(
        fmt::format(
            fmt::runtime(tx("Inicio: {} | Dur: {}", "Offset: {} | Len: {}")),
            formatDurationPrecise(clip.offsetMs),
            formatDurationPrecise(static_cast<int>(std::lround(mashupClipEffectiveDurationMs(clip))))),
        ui::palette::info);
    float const valMaxW = inspectorValueMaxWidth();
    for (auto& binding : m_paramBindings) {
        if (!binding.label) continue;
        std::string const text = formatParamValue(binding.param);
        binding.label->setString(text.c_str());
        binding.label->limitLabelWidth(valMaxW, 0.27f, 0.12f);
    }
}

void MashupStudioLayer::ccTouchEnded(CCTouch*, CCEvent*) {
    if (m_dragMode != DragMode::None) {
        bool const wasClipDrag =
            m_dragMode == DragMode::Move ||
            m_dragMode == DragMode::TrimStart ||
            m_dragMode == DragMode::TrimEnd;
        m_dragMode = DragMode::None;
        m_dragClip = -1;
        m_dragUndoPushed = false;
        m_snapGuideMs = -1;
        if (wasClipDrag) {
            stopPreviewIfNeeded();
            markDraftDirty();
            redrawTimeline();
            refreshInspectorValues();
            setStatus(tx("Listo.", "Ready."), ui::palette::muted);
        }
    }
}

void MashupStudioLayer::ccTouchCancelled(CCTouch*, CCEvent*) {
    ccTouchEnded(nullptr, nullptr);
}

// ---------------------------------------------------------------- inspector

void MashupStudioLayer::scheduleInspectorRebuild() {
    if (m_inspectorRebuildQueued) return;
    m_inspectorRebuildQueued = true;
    WeakRef<MashupStudioLayer> weak = this;
    Loader::get()->queueInMainThread([weak] {
        auto self = weak.lock();
        if (!self) return;
        self->m_inspectorRebuildQueued = false;
        if (paimon::isRuntimeShuttingDown() || self->m_closing) return;
        self->rebuildInspectorParams();
        self->refreshInspectorValues();
    });
}

void MashupStudioLayer::setInspectorTab(int tab) {
    m_inspectorTab = static_cast<InspectorTab>(std::clamp(tab, 0, 3));
    Mod::get()->setSavedValue<int>("mashupInspectorTab", static_cast<int>(m_inspectorTab));
    rebuildInspectorParams();
    refreshInspectorValues();
}

float MashupStudioLayer::inspectorValueMaxWidth() const {
    float const wellW = m_inspectorPanelRect.size.width - 18.f;
    float const cellW = (wellW - 20.f) / 4.f;
    return std::max(22.f, cellW - 38.f);
}

char const* MashupStudioLayer::paramTitle(ParamId param) {
    switch (param) {
        case ParamId::Offset: return tx("Inicio", "Offset");
        case ParamId::Start: return tx("Recorte", "Trim");
        case ParamId::Length: return tx("Duracion", "Length");
        case ParamId::Speed: return tx("Velocidad", "Speed");
        case ParamId::Volume: return tx("Volumen", "Volume");
        case ParamId::Pan: return tx("Paneo", "Pan");
        case ParamId::FadeIn: return "Fade In";
        case ParamId::FadeOut: return "Fade Out";
        case ParamId::Pitch: return tx("Tono", "Pitch");
        case ParamId::Bass: return tx("Graves", "Bass");
        case ParamId::Treble: return tx("Agudos", "Treble");
        case ParamId::Echo: return "Echo";
        case ParamId::Reverb: return "Reverb";
        case ParamId::LowPass: return tx("Pasa Bajos", "Low Pass");
        case ParamId::HighPass: return tx("Pasa Altos", "High Pass");
        case ParamId::MasterVol: return tx("Vol. Master", "Master Vol");
        case ParamId::Normalize: return tx("Normalizar", "Normalize");
        case ParamId::MasterFadeIn: return "Fade In";
        case ParamId::MasterFadeOut: return "Fade Out";
    }
    return "";
}

std::string MashupStudioLayer::formatParamValue(ParamId param) const {
    auto const* clip = selectedClip();
    switch (param) {
        case ParamId::MasterVol:
            return fmt::format("{:.0f}%", m_project.masterVolume * 100.f);
        case ParamId::Normalize:
            return m_project.normalize ? "ON" : "OFF";
        case ParamId::MasterFadeIn:
            return m_project.masterFadeInMs <= 0 ? "OFF" : fmt::format("{:.1f}s", m_project.masterFadeInMs / 1000.f);
        case ParamId::MasterFadeOut:
            return m_project.masterFadeOutMs <= 0 ? "OFF" : fmt::format("{:.1f}s", m_project.masterFadeOutMs / 1000.f);
        default:
            break;
    }
    if (!clip) return "--";

    auto msText = [](int ms) { return fmt::format("{:.2f}s", std::max(0, ms) / 1000.0); };
    switch (param) {
        case ParamId::Offset: return msText(clip->offsetMs);
        case ParamId::Start: return msText(clip->trimStartMs);
        case ParamId::Length: return msText(mashupClipLengthMs(*clip));
        case ParamId::Speed: return fmt::format("{:.2f}x", clip->speed);
        case ParamId::Volume: return fmt::format("{:.0f}%", clip->volume * 100.f);
        case ParamId::Pan: {
            float const pan = std::clamp(clip->pan, -1.f, 1.f);
            if (std::abs(pan) < 0.05f) return "C";
            if (pan < 0.f) return fmt::format("L{:.0f}", -pan * 100.f);
            return fmt::format("R{:.0f}", pan * 100.f);
        }
        case ParamId::FadeIn:
            return clip->fadeInMs <= 0 ? "OFF" : fmt::format("{:.1f}s", clip->fadeInMs / 1000.f);
        case ParamId::FadeOut:
            return clip->fadeOutMs <= 0 ? "OFF" : fmt::format("{:.1f}s", clip->fadeOutMs / 1000.f);
        case ParamId::Pitch:
            if (std::abs(clip->pitchSemitones) < 0.05f) return "0 st";
            return fmt::format("{:+.0f} st", clip->pitchSemitones);
        case ParamId::Bass:
            if (std::abs(clip->bassDb) < 0.05f) return "0 dB";
            return fmt::format("{:+.0f} dB", clip->bassDb);
        case ParamId::Treble:
            if (std::abs(clip->trebleDb) < 0.05f) return "0 dB";
            return fmt::format("{:+.0f} dB", clip->trebleDb);
        case ParamId::Echo:
            return clip->echoMs <= 0 ? "OFF" : fmt::format("{} ms", clip->echoMs);
        case ParamId::Reverb:
            return clip->reverb ? "ON" : "OFF";
        case ParamId::LowPass:
            return clip->lowPassHz <= 0 ? "OFF" : fmt::format("{} Hz", clip->lowPassHz);
        case ParamId::HighPass:
            return clip->highPassHz <= 0 ? "OFF" : fmt::format("{} Hz", clip->highPassHz);
        default:
            return "--";
    }
}

void MashupStudioLayer::rebuildInspectorParams() {
    if (!m_inspectorParamsRoot || !m_inspectorParamsMenu) return;
    m_inspectorParamsRoot->removeAllChildren();
    m_inspectorParamsMenu->removeAllChildren();
    m_paramBindings.clear();
    m_stepButtons.clear();
    m_heldStepIndex = -1;
    m_holdElapsed = 0.f;
    m_holdRepeatTimer = 0.f;
    m_suppressNextStepClick = false;

    bool const master = m_inspectorTab == InspectorTab::Master;
    MashupClip* clip = selectedClip();
    if (!master && !clip) {
        if (m_inspectorHint) {
            m_inspectorHint->setVisible(true);
            m_inspectorHint->setString(tx("Selecciona un clip en la linea de tiempo", "Select a clip on the timeline"));
            m_inspectorHint->limitLabelWidth(m_inspectorPanelRect.size.width - 36.f, 0.38f, 0.20f);
        }
        return;
    }
    if (m_inspectorHint) m_inspectorHint->setVisible(false);

    struct ActionCard {
        int slot = 0; // 0..7
        char const* title = "";
        char const* btnText = "";
        ui::Btn skin = ui::Btn::Cyan;
        std::function<void()> onPress;
    };

    std::vector<ParamId> params;
    std::vector<ActionCard> actionCards;
    switch (m_inspectorTab) {
        case InspectorTab::Time:
            params = {ParamId::Offset, ParamId::Start, ParamId::Length, ParamId::Speed};
            actionCards = {
                {4, tx("Alinear", "Align"), tx("Al cabezal", "Playhead"), ui::Btn::Cyan,
                    [this] { this->onClipSnapToPlayhead(); }},
                {5, tx("Encadenar", "Chain"), tx("Tras ant.", "After Prev"), ui::Btn::Blue,
                    [this] { this->onClipAfterPrev(); }},
                {6, tx("Dividir", "Split"), tx("Cortar", "Split"), ui::Btn::Pink,
                    [this] { this->onClipSplit(); }},
                {7, tx("Reiniciar", "Reset"), tx("Full Clip", "Full Clip"), ui::Btn::Gray,
                    [this] { this->onClipResetTime(); }},
            };
            break;
        case InspectorTab::Mix:
            params = {ParamId::Volume, ParamId::Pan, ParamId::FadeIn, ParamId::FadeOut};
            actionCards = {
                {4, tx("Reiniciar", "Reset"), tx("Reset Mix", "Reset Mix"), ui::Btn::Gray,
                    [this] { this->onClipResetMix(); }},
                {5, tx("Transicion", "Transition"), "Crossfade", ui::Btn::Cyan,
                    [this] { this->onClipQuickCrossfade(); }},
            };
            break;
        case InspectorTab::Fx:
            params = {
                ParamId::Pitch, ParamId::Bass, ParamId::Treble, ParamId::Echo,
                ParamId::Reverb, ParamId::LowPass, ParamId::HighPass
            };
            actionCards = {
                {7, "Preset",
                    mashupFxPresetName(static_cast<MashupFxPreset>(
                        m_fxPresetIndex % static_cast<int>(MashupFxPreset::Count))),
                    ui::Btn::Cyan,
                    [this] { this->onCycleFxPreset(); }},
            };
            break;
        case InspectorTab::Master:
            params = {ParamId::MasterVol, ParamId::Normalize, ParamId::MasterFadeIn, ParamId::MasterFadeOut};
            actionCards = {
                {4, tx("Proyecto", "Project"), tx("Nombre", "Rename"), ui::Btn::Blue,
                    [this] { this->onRenameProject(); }},
                {5, tx("Orden", "Order"), tx("Secuenciar", "Sequence"), ui::Btn::Cyan,
                    [this] { this->onAutoSequence(); }},
                {6, tx("Ganancia", "Gain"), tx("Balancear", "Auto-Lvl"), ui::Btn::Green,
                    [this] { this->onAutoBalance(); }},
                {7, tx("Archivo", "Library"), tx("Proyectos", "Projects"), ui::Btn::Pink,
                    [this] { this->onOpenProjectsPopup(); }},
            };
            break;
    }

    float const wellX = 9.f;
    float const wellY = 30.f;
    float const wellW = m_inspectorPanelRect.size.width - 18.f;
    float const wellH = std::max(44.f, m_inspectorPanelRect.size.height - 58.f);

    constexpr float kPad = 4.f;
    constexpr float kColGap = 4.f;
    constexpr float kRowGap = 4.f;
    float const cellW = (wellW - 2.f * kPad - 3.f * kColGap) / 4.f;
    float const cellH = (wellH - 2.f * kPad - kRowGap) / 2.f;
    float const valMaxW = std::max(22.f, cellW - 38.f);

    auto placeCardShell = [&](int slot, char const* titleText, float& outCx, float& outCtrlY) {
        int const col = slot % 4;
        int const row = slot / 4;
        float const cellX = wellX + kPad + static_cast<float>(col) * (cellW + kColGap);
        float const cellY = wellY + wellH - kPad - static_cast<float>(row + 1) * cellH - static_cast<float>(row) * kRowGap;
        outCx = cellX + cellW * 0.5f;
        outCtrlY = cellY + 11.f;
        if (auto* card = ui::makeInset({cellW, cellH}, 90, {0, 0, 0})) {
            card->setPosition({cellX, cellY});
            m_inspectorParamsRoot->addChild(card, 0);
        }
        if (auto* title = CCLabelBMFont::create(titleText, "bigFont.fnt")) {
            title->setColor({255, 220, 120});
            title->limitLabelWidth(cellW - 8.f, 0.21f, 0.11f);
            title->setPosition({outCx, cellY + cellH - 8.f});
            m_inspectorParamsRoot->addChild(title, 1);
        }
    };

    for (std::size_t i = 0; i < params.size(); ++i) {
        ParamId const id = params[i];
        float cx = 0.f, ctrlY = 0.f;
        placeCardShell(static_cast<int>(i), paramTitle(id), cx, ctrlY);

        if (id == ParamId::Reverb || id == ParamId::Normalize) {
            auto* toggleBtn = ui::makeButton("OFF", [this, id] { this->toggleBoolParam(id); },
                ui::Btn::Gray, std::min(52.f, cellW - 10.f), 0.40f, "bigFont.fnt");
            if (toggleBtn) {
                toggleBtn->setPosition({cx, ctrlY});
                m_inspectorParamsMenu->addChild(toggleBtn);
                m_paramBindings.push_back(ParamBinding{id, nullptr, toggleBtn});
            }
            continue;
        }

        if (auto* value = CCLabelBMFont::create("--", "bigFont.fnt")) {
            value->setColor(ui::palette::text);
            value->limitLabelWidth(valMaxW, 0.27f, 0.12f);
            value->setPosition({cx, ctrlY});
            m_inspectorParamsRoot->addChild(value, 1);
            m_paramBindings.push_back(ParamBinding{id, value, nullptr});
        }
        // Tap value label area to reset parameter to its default
        if (auto* hitNode = CCNode::create()) {
            hitNode->setContentSize({std::max(24.f, cellW - 36.f), 16.f});
            auto* resetHit = CCMenuItemExt::createSpriteExtra(hitNode, [this, id](CCMenuItemSpriteExtra*) {
                this->resetParamToDefault(id);
            });
            if (resetHit) {
                resetHit->m_scaleMultiplier = 1.0f;
                resetHit->setPosition({cx, ctrlY});
                m_inspectorParamsMenu->addChild(resetHit);
            }
        }
        float const stepOffset = std::max(16.f, cellW * 0.5f - 12.f);
        if (auto* minus = ui::makeButton("-", [this, id] {
                if (m_suppressNextStepClick) { m_suppressNextStepClick = false; return; }
                this->adjustParam(id, -1);
            }, ui::Btn::Gray, 16.f, 0.40f, "bigFont.fnt")) {
            minus->setPosition({cx - stepOffset, ctrlY});
            m_inspectorParamsMenu->addChild(minus);
            m_stepButtons.push_back(StepBtnBinding{minus, id, -1});
        }
        if (auto* plus = ui::makeButton("+", [this, id] {
                if (m_suppressNextStepClick) { m_suppressNextStepClick = false; return; }
                this->adjustParam(id, 1);
            }, ui::Btn::Gray, 16.f, 0.40f, "bigFont.fnt")) {
            plus->setPosition({cx + stepOffset, ctrlY});
            m_inspectorParamsMenu->addChild(plus);
            m_stepButtons.push_back(StepBtnBinding{plus, id, 1});
        }
    }

    for (auto const& card : actionCards) {
        float cx = 0.f, ctrlY = 0.f;
        placeCardShell(card.slot, card.title, cx, ctrlY);
        if (auto* btn = ui::makeButton(card.btnText, card.onPress,
                card.skin, std::min(60.f, cellW - 8.f), 0.36f, "bigFont.fnt")) {
            btn->setPosition({cx, ctrlY});
            m_inspectorParamsMenu->addChild(btn);
        }
    }
}

void MashupStudioLayer::refreshInspectorValues() {
    for (std::size_t i = 0; i < m_tabItems.size() && i < 4; ++i) {
        auto* btn = m_tabItems[i];
        if (!btn) continue;
        bool const active = static_cast<int>(m_inspectorTab) == static_cast<int>(i);
        updateButtonInPlace(btn, nullptr, active ? ui::Btn::Cyan : ui::Btn::Gray,
            active ? ccColor3B{255, 255, 255} : ccColor3B{215, 220, 232});
        btn->setOpacity(active ? 255 : 210);
    }

    MashupClip* clip = selectedClip();
    if (m_inspectorClipLabel) {
        if (clip && m_inspectorClipMaxW >= 24.f) {
            std::string const label = fmt::format("#{} {}", m_selectedClip + 1,
                clip->title.empty() ? stemLabel(clip->sourcePath) : clip->title);
            m_inspectorClipLabel->setString(label.c_str());
            m_inspectorClipLabel->limitLabelWidth(m_inspectorClipMaxW, 0.32f, 0.16f);
            m_inspectorClipLabel->setVisible(true);
        } else {
            m_inspectorClipLabel->setVisible(false);
        }
    }

    float const valMaxW = inspectorValueMaxWidth();

    for (auto& binding : m_paramBindings) {
        if (binding.toggleBtn) {
            bool const on = binding.param == ParamId::Normalize
                ? m_project.normalize
                : (clip && clip->reverb);
            updateButtonInPlace(binding.toggleBtn, on ? "ON" : "OFF",
                on ? ui::Btn::Green : ui::Btn::Gray,
                on ? ccColor3B{255, 255, 255} : ui::palette::muted);
            continue;
        }
        if (!binding.label) continue;
        std::string const text = formatParamValue(binding.param);
        binding.label->setString(text.c_str());
        binding.label->limitLabelWidth(valMaxW, 0.27f, 0.12f);
    }

    bool const hasClip = clip != nullptr;
    auto styleAction = [](CCMenuItemSpriteExtra* btn, bool enabled, ui::Btn skin) {
        if (!btn) return;
        btn->setEnabled(enabled);
        updateButtonInPlace(btn, nullptr, enabled ? skin : ui::Btn::Gray,
            enabled ? ccColor3B{255, 255, 255} : ui::palette::dim);
        btn->setOpacity(enabled ? 255 : 120);
    };
    int const count = static_cast<int>(m_project.clips.size());
    styleAction(m_actionMute, hasClip, (clip && clip->muted) ? ui::Btn::Red : ui::Btn::Gray);
    styleAction(m_actionSolo, hasClip, (clip && clip->solo) ? ui::Btn::Cyan : ui::Btn::Gray);
    styleAction(m_actionDuplicate, hasClip, ui::Btn::Blue);
    styleAction(m_actionDelete, hasClip, ui::Btn::Pink);
    styleAction(m_actionUp, hasClip && m_selectedClip > 0, ui::Btn::Blue);
    styleAction(m_actionDown, hasClip && m_selectedClip + 1 < count, ui::Btn::Blue);
}

void MashupStudioLayer::toggleBoolParam(ParamId param) {
    if (param == ParamId::Normalize) {
        adjustParam(param, m_project.normalize ? -1 : 1);
    } else if (param == ParamId::Reverb) {
        auto* clip = selectedClip();
        if (!clip) return;
        adjustParam(param, clip->reverb ? -1 : 1);
    }
}

void MashupStudioLayer::adjustParam(ParamId id, int direction) {
    if (direction == 0) return;

    bool const recordUndo = !m_suppressNextStepClick;

    if (id == ParamId::MasterVol) {
        if (recordUndo) pushUndoState();
        float v = std::round((m_project.masterVolume + direction * 0.1f) * 10.f) / 10.f;
        m_project.masterVolume = std::clamp(v, 0.f, 2.f);
        stopPreviewIfNeeded();
        markDraftDirty();
        refreshInspectorValues();
        return;
    }
    if (id == ParamId::Normalize) {
        if (recordUndo) pushUndoState();
        m_project.normalize = direction > 0;
        stopPreviewIfNeeded();
        markDraftDirty();
        refreshInspectorValues();
        return;
    }
    if (id == ParamId::MasterFadeIn) {
        if (recordUndo) pushUndoState();
        m_project.masterFadeInMs = std::clamp(m_project.masterFadeInMs + direction * 250, 0, 30000);
        stopPreviewIfNeeded();
        markDraftDirty();
        refreshInspectorValues();
        return;
    }
    if (id == ParamId::MasterFadeOut) {
        if (recordUndo) pushUndoState();
        m_project.masterFadeOutMs = std::clamp(m_project.masterFadeOutMs + direction * 250, 0, 30000);
        stopPreviewIfNeeded();
        markDraftDirty();
        refreshInspectorValues();
        return;
    }

    auto* clip = selectedClip();
    if (!clip) return;
    if (recordUndo) pushUndoState();

    switch (id) {
        case ParamId::Offset:
            clip->offsetMs = std::clamp(clip->offsetMs + direction * 250, 0, kMashupMaxTimelineMs);
            break;
        case ParamId::Start: {
            int const initLen = std::max(kMashupMinClipMs, mashupClipLengthMs(*clip));
            int const currentEnd = clip->trimStartMs + initLen;
            int const end = clip->sourceDurationMs > 0 ? std::min(currentEnd, clip->sourceDurationMs) : currentEnd;
            int const maxStart = std::max(0, end - kMashupMinClipMs);
            int const newStart = std::clamp(clip->trimStartMs + direction * 250, 0, maxStart);
            clip->trimStartMs = newStart;
            clip->lengthMs = std::max(kMashupMinClipMs, end - newStart);
            break;
        }
        case ParamId::Length: {
            int const cur = mashupClipLengthMs(*clip);
            int const maxLen = clip->sourceDurationMs > 0
                ? std::max(kMashupMinClipMs, clip->sourceDurationMs - clip->trimStartMs)
                : kMashupMaxTimelineMs;
            clip->lengthMs = std::clamp(cur + direction * 250, kMashupMinClipMs, maxLen);
            break;
        }
        case ParamId::Speed: {
            float const v = std::round((clip->speed + direction * 0.05f) * 20.f) / 20.f;
            clip->speed = std::clamp(v, kMashupMinSpeed, kMashupMaxSpeed);
            break;
        }
        case ParamId::Volume: {
            float const v = std::round((clip->volume + direction * 0.1f) * 10.f) / 10.f;
            clip->volume = std::clamp(v, 0.f, 2.f);
            break;
        }
        case ParamId::Pan: {
            float const v = std::round((clip->pan + direction * 0.1f) * 10.f) / 10.f;
            clip->pan = std::clamp(v, -1.f, 1.f);
            break;
        }
        case ParamId::FadeIn:
            clip->fadeInMs = std::clamp(clip->fadeInMs + direction * 250, 0, 60000);
            break;
        case ParamId::FadeOut:
            clip->fadeOutMs = std::clamp(clip->fadeOutMs + direction * 250, 0, 60000);
            break;
        case ParamId::Pitch:
            clip->pitchSemitones = std::clamp(std::round(clip->pitchSemitones) + static_cast<float>(direction), -12.f, 12.f);
            break;
        case ParamId::Bass:
            clip->bassDb = std::clamp(std::round(clip->bassDb) + static_cast<float>(direction), -12.f, 12.f);
            break;
        case ParamId::Treble:
            clip->trebleDb = std::clamp(std::round(clip->trebleDb) + static_cast<float>(direction), -12.f, 12.f);
            break;
        case ParamId::Echo:
            if (clip->echoMs <= 0) {
                clip->echoMs = direction > 0 ? 120 : 0;
            } else {
                clip->echoMs += direction * 40;
                if (clip->echoMs <= 0) clip->echoMs = 0;
            }
            clip->echoMs = std::clamp(clip->echoMs, 0, 1000);
            break;
        case ParamId::Reverb:
            clip->reverb = direction > 0;
            break;
        case ParamId::LowPass:
            if (clip->lowPassHz <= 0) {
                if (direction > 0) clip->lowPassHz = 8000;
            } else {
                clip->lowPassHz += direction * 500;
                if (clip->lowPassHz < 500) clip->lowPassHz = 0;
            }
            if (clip->lowPassHz > 0) clip->lowPassHz = std::clamp(clip->lowPassHz, 200, 20000);
            break;
        case ParamId::HighPass:
            if (clip->highPassHz <= 0) {
                if (direction > 0) clip->highPassHz = 150;
            } else {
                clip->highPassHz += direction * 50;
                if (clip->highPassHz < 50) clip->highPassHz = 0;
            }
            if (clip->highPassHz > 0) clip->highPassHz = std::clamp(clip->highPassHz, 20, 20000);
            break;
        default:
            break;
    }

    clampMashupClip(*clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
}

void MashupStudioLayer::resetParamToDefault(ParamId id) {
    switch (id) {
        case ParamId::MasterVol:
            if (std::abs(m_project.masterVolume - 1.f) < 0.001f) return;
            pushUndoState();
            m_project.masterVolume = 1.f;
            break;
        case ParamId::MasterFadeIn:
            if (m_project.masterFadeInMs == 0) return;
            pushUndoState();
            m_project.masterFadeInMs = 0;
            break;
        case ParamId::MasterFadeOut:
            if (m_project.masterFadeOutMs == 0) return;
            pushUndoState();
            m_project.masterFadeOutMs = 0;
            break;
        case ParamId::Normalize:
            if (!m_project.normalize) return;
            pushUndoState();
            m_project.normalize = false;
            break;
        default: {
            auto* clip = selectedClip();
            if (!clip) return;
            pushUndoState();
            switch (id) {
                case ParamId::Offset: clip->offsetMs = 0; break;
                case ParamId::Start: clip->trimStartMs = 0; break;
                case ParamId::Length:
                    clip->lengthMs = clip->sourceDurationMs > clip->trimStartMs
                        ? clip->sourceDurationMs - clip->trimStartMs : 0;
                    break;
                case ParamId::Speed: clip->speed = 1.f; break;
                case ParamId::Volume: clip->volume = 1.f; break;
                case ParamId::Pan: clip->pan = 0.f; break;
                case ParamId::FadeIn: clip->fadeInMs = 0; break;
                case ParamId::FadeOut: clip->fadeOutMs = 0; break;
                case ParamId::Pitch: clip->pitchSemitones = 0.f; break;
                case ParamId::Bass: clip->bassDb = 0.f; break;
                case ParamId::Treble: clip->trebleDb = 0.f; break;
                case ParamId::Echo: clip->echoMs = 0; break;
                case ParamId::Reverb: clip->reverb = false; break;
                case ParamId::LowPass: clip->lowPassHz = 0; break;
                case ParamId::HighPass: clip->highPassHz = 0; break;
                default: break;
            }
            clampMashupClip(*clip);
            break;
        }
    }
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(fmt::format(fmt::runtime(tx("Reiniciado: {}", "Reset: {}")), paramTitle(id)), ui::palette::info);
}

// ---------------------------------------------------------------- actions

void MashupStudioLayer::pushUndoState() {
    m_undoStack.push_back(m_project);
    if (m_undoStack.size() > kMaxUndoStates) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
    refreshTimelineHeader();
}

void MashupStudioLayer::onUndo() {
    if (m_undoStack.empty()) return;
    m_redoStack.push_back(m_project);
    m_project = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    if (m_project.clips.empty()) {
        m_selectedClip = -1;
        m_timelineRowOffset = 0;
    } else {
        m_selectedClip = std::clamp(m_selectedClip, 0, static_cast<int>(m_project.clips.size()) - 1);
        ensureRowVisible(m_selectedClip);
    }
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
    setStatus(tx("Deshacer", "Undo"), ui::palette::info);
}

void MashupStudioLayer::onRedo() {
    if (m_redoStack.empty()) return;
    m_undoStack.push_back(m_project);
    m_project = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    if (m_project.clips.empty()) {
        m_selectedClip = -1;
        m_timelineRowOffset = 0;
    } else {
        m_selectedClip = std::clamp(m_selectedClip, 0, static_cast<int>(m_project.clips.size()) - 1);
        ensureRowVisible(m_selectedClip);
    }
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
    setStatus(tx("Rehacer", "Redo"), ui::palette::info);
}

void MashupStudioLayer::toggleLoopPreview() {
    m_loopPreview = !m_loopPreview;
    refreshTimelineHeader();
    setStatus(m_loopPreview ? tx("Loop activado.", "Loop enabled.") : tx("Loop desactivado.", "Loop disabled."),
        m_loopPreview ? ui::palette::success : ui::palette::muted);
}

void MashupStudioLayer::toggleSnap() {
    m_snapEnabled = !m_snapEnabled;
    m_snapGuideMs = -1;
    refreshTimelineHeader();
    redrawTimeline();
    setStatus(m_snapEnabled ? tx("Snap activado.", "Snap enabled.") : tx("Snap desactivado.", "Snap disabled."),
        m_snapEnabled ? ui::palette::info : ui::palette::muted);
}

void MashupStudioLayer::onClipMute() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    clip->muted = !clip->muted;
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipSolo() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    clip->solo = !clip->solo;
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipDuplicate() {
    auto* clip = selectedClip();
    if (!clip || m_selectedClip < 0) return;
    pushUndoState();
    MashupClip copy = *clip;
    copy.id = makeClipId();
    m_project.clips.push_back(std::move(copy));
    m_selectedClip = static_cast<int>(m_project.clips.size()) - 1;
    ensureRowVisible(m_selectedClip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipDelete() {
    if (m_selectedClip < 0 || m_selectedClip >= static_cast<int>(m_project.clips.size())) return;
    pushUndoState();
    int const idx = m_selectedClip;
    m_project.clips.erase(m_project.clips.begin() + idx);
    if (m_project.clips.empty()) {
        m_selectedClip = -1;
        m_timelineRowOffset = 0;
    } else {
        m_selectedClip = std::min(idx, static_cast<int>(m_project.clips.size()) - 1);
        ensureRowVisible(m_selectedClip);
    }
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipMoveUp() {
    if (m_selectedClip <= 0 || m_selectedClip >= static_cast<int>(m_project.clips.size())) return;
    pushUndoState();
    std::swap(m_project.clips[static_cast<std::size_t>(m_selectedClip)],
              m_project.clips[static_cast<std::size_t>(m_selectedClip - 1)]);
    --m_selectedClip;
    ensureRowVisible(m_selectedClip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipMoveDown() {
    int const count = static_cast<int>(m_project.clips.size());
    if (m_selectedClip < 0 || m_selectedClip + 1 >= count) return;
    pushUndoState();
    std::swap(m_project.clips[static_cast<std::size_t>(m_selectedClip)],
              m_project.clips[static_cast<std::size_t>(m_selectedClip + 1)]);
    ++m_selectedClip;
    ensureRowVisible(m_selectedClip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
}

void MashupStudioLayer::onClipSplit() {
    auto* clip = selectedClip();
    if (!clip || m_selectedClip < 0) return;
    std::string const rightId = makeClipId();
    MashupClip leftPart, rightPart;
    if (!mashupSplitClipAt(*clip, m_playheadMs, rightId, leftPart, rightPart)) {
        setStatus(tx("Mueve el cabezal dentro del clip para cortar.", "Move playhead inside the clip to split."),
            ui::palette::warning);
        return;
    }
    pushUndoState();
    int const idx = m_selectedClip;
    m_project.clips[static_cast<std::size_t>(idx)] = std::move(leftPart);
    m_project.clips.insert(m_project.clips.begin() + idx + 1, std::move(rightPart));
    m_selectedClip = idx + 1;
    ensureRowVisible(m_selectedClip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
    setStatus(tx("Clip cortado en el cabezal.", "Clip split at playhead."), ui::palette::success);
}

void MashupStudioLayer::onClipSnapToPlayhead() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    clip->offsetMs = std::clamp(m_playheadMs, 0, kMashupMaxTimelineMs);
    clampMashupClip(*clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Alineado al cabezal.", "Snapped to playhead."), ui::palette::info);
}

void MashupStudioLayer::onClipAfterPrev() {
    if (m_selectedClip <= 0 || m_selectedClip >= static_cast<int>(m_project.clips.size())) {
        setStatus(tx("No hay un clip anterior.", "No previous clip."), ui::palette::warning);
        return;
    }
    auto const& prev = m_project.clips[static_cast<std::size_t>(m_selectedClip - 1)];
    int const target = static_cast<int>(std::lround(mashupClipEndMs(prev)));
    pushUndoState();
    auto& clip = m_project.clips[static_cast<std::size_t>(m_selectedClip)];
    clip.offsetMs = std::clamp(target, 0, kMashupMaxTimelineMs);
    clampMashupClip(clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Colocado tras el anterior.", "Placed after previous."), ui::palette::info);
}

void MashupStudioLayer::onClipResetTime() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    clip->trimStartMs = 0;
    clip->lengthMs = clip->sourceDurationMs;
    clip->speed = 1.0f;
    clampMashupClip(*clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Recorte y velocidad reiniciados.", "Trim and speed reset."), ui::palette::info);
}

void MashupStudioLayer::onClipResetMix() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    mashupResetClipMix(*clip);
    clampMashupClip(*clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Mezcla reiniciada.", "Mix reset."), ui::palette::info);
}

void MashupStudioLayer::onClipQuickCrossfade() {
    auto* clip = selectedClip();
    if (!clip) return;
    pushUndoState();
    clip->fadeInMs = 1500;
    clip->fadeOutMs = 1500;
    clampMashupClip(*clip);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Crossfade 1.5s aplicado.", "1.5s crossfade applied."), ui::palette::info);
}

void MashupStudioLayer::onCycleFxPreset() {
    auto* clip = selectedClip();
    if (!clip) return;
    int const count = static_cast<int>(MashupFxPreset::Count);
    m_fxPresetIndex = (m_fxPresetIndex + 1) % count;
    auto const preset = static_cast<MashupFxPreset>(m_fxPresetIndex);
    pushUndoState();
    mashupApplyFxPreset(*clip, preset);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    scheduleInspectorRebuild();
    refreshInspectorValues();
    setStatus(fmt::format("Preset: {}", mashupFxPresetName(preset)), ui::palette::info);
}

void MashupStudioLayer::onRenameProject() {
    WeakRef<MashupStudioLayer> weak = this;
    if (auto* popup = MashupRenamePopup::create(m_project.name, [weak](std::string newName) {
        auto self = weak.lock();
        if (!self || self->m_closing) return;
        self->pushUndoState();
        self->m_project.name = std::move(newName);
        self->markDraftDirty();
        self->setStatus(fmt::format(fmt::runtime(tx("Nombre: {}", "Name: {}")), self->m_project.name),
            ui::palette::success);
    })) {
        popup->show();
    }
}

void MashupStudioLayer::onAutoSequence() {
    if (m_project.clips.empty()) return;
    pushUndoState();
    mashupAutoSequence(m_project, 1500);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Clips secuenciados con crossfade.", "Clips sequenced with crossfade."), ui::palette::success);
}

void MashupStudioLayer::onAutoBalance() {
    if (m_project.clips.empty()) return;
    pushUndoState();
    mashupAutoBalance(m_project);
    stopPreviewIfNeeded();
    markDraftDirty();
    redrawTimeline();
    refreshInspectorValues();
    setStatus(tx("Volumen balanceado.", "Clip volumes balanced."), ui::palette::success);
}

void MashupStudioLayer::onOpenProjectsPopup() {
    WeakRef<MashupStudioLayer> weak = this;
    auto onSave = [weak](std::string& outName) -> bool {
        auto self = weak.lock();
        if (!self || self->m_closing) return false;
        auto const dir = self->projectsDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) return false;
        outName = mashupSafeFileName(self->m_project.name);
        auto const dest = dir / paimon::paths::fromUtf8(outName + ".json");
        return paimon::file::writeAtomically(dest, serializeProjectJson(self->m_project));
    };
    auto onLoad = [weak](std::filesystem::path const& filePath) -> bool {
        auto self = weak.lock();
        if (!self || self->m_closing) return false;
        auto data = geode::utils::file::readString(paimon::paths::toSdkPath(filePath));
        if (!data) return false;
        MashupProject loaded;
        if (!deserializeProjectJson(data.unwrap(), loaded)) return false;
        self->pushUndoState();
        self->stopPreviewIfNeeded();
        self->m_project = std::move(loaded);
        self->m_clipCounter = static_cast<std::uint64_t>(self->m_project.clips.size());
        self->m_selectedClip = self->m_project.clips.empty() ? -1 : 0;
        self->m_timelineRowOffset = 0;
        self->m_timelineZoom = 1.0f;
        self->m_timelineScrollMs = 0.0;
        self->m_playheadMs = 0;
        self->markDraftDirty();
        self->redrawTimeline();
        self->scheduleInspectorRebuild();
        self->refreshInspectorValues();
        self->reprobeEstimatedClips();
        self->setStatus(fmt::format(fmt::runtime(tx("Cargado: {}", "Loaded: {}")), self->m_project.name),
            ui::palette::success);
        return true;
    };
    auto summarize = [](std::filesystem::path const& filePath) -> std::string {
        auto data = geode::utils::file::readString(paimon::paths::toSdkPath(filePath));
        if (!data) return {};
        MashupProject tmp;
        if (!deserializeProjectJson(data.unwrap(), tmp)) return {};
        int const n = static_cast<int>(tmp.clips.size());
        double endMs = 0.0;
        for (auto const& c : tmp.clips) endMs = std::max(endMs, mashupClipEndMs(c));
        return fmt::format("{} {}  |  {}", n, n == 1 ? "clip" : "clips",
            formatDurationShort(static_cast<int>(std::lround(endMs))));
    };
    if (auto* popup = MashupProjectsPopup::create(projectsDir(), m_project.name, onSave, onLoad, summarize)) {
        popup->show();
    }
}

void MashupStudioLayer::onClear() {
    if (m_project.clips.empty()) return;
    WeakRef<MashupStudioLayer> weak = this;
    PopupManager::get().quickPopup(
        tx("Vaciar proyecto", "Clear project"),
        tx("Se quitaran todos los clips del mashup.\n¿Continuar?", "All mashup clips will be removed.\nContinue?"),
        tx("Cancelar", "Cancel"),
        tx("Vaciar", "Clear"),
        [weak](FLAlertLayer*, bool yes) {
            if (!yes) return;
            auto self = weak.lock();
            if (!self || self->m_closing) return;
            self->pushUndoState();
            self->stopPreviewIfNeeded();
            self->m_project.clips.clear();
            self->m_project.masterVolume = 1.f;
            self->m_project.normalize = false;
            self->m_project.masterFadeInMs = 0;
            self->m_project.masterFadeOutMs = 0;
            self->m_selectedClip = -1;
            self->m_timelineRowOffset = 0;
            self->m_timelineZoom = 1.0f;
            self->m_timelineScrollMs = 0.0;
            self->m_playheadMs = 0;
            self->m_dragMode = DragMode::None;
            self->m_dragClip = -1;
            self->m_snapGuideMs = -1;
            self->markDraftDirty();
            self->redrawTimeline();
            self->scheduleInspectorRebuild();
            self->refreshInspectorValues();
            self->setStatus(tx("Proyecto vaciado.", "Project cleared."), ui::palette::muted);
        }
    ).showInstant();
}

void MashupStudioLayer::ensureFfmpeg(std::function<void()> onReady) {
    if (!mashupPlatformSupportsFfmpeg()) {
        setStatus(tx("No disponible en movil.", "Not available on mobile."), ui::palette::warning);
        Notification::create(
            tx("ffmpeg no esta soportado en esta plataforma.", "ffmpeg is not supported on this platform."),
            NotificationIcon::Warning, 4.f)->show();
        return;
    }
    if (!mashupResolveFfmpeg().empty()) {
        if (onReady) onReady();
        return;
    }
    if (FfmpegBootstrap::get().isDownloading()) {
        setStatus(tx("ffmpeg instalando...espera.", "ffmpeg installing...please wait."), ui::palette::warning);
        return;
    }

    WeakRef<MashupStudioLayer> weakThis = this;
    auto ready = std::make_shared<std::function<void()>>(std::move(onReady));
    PopupManager::get().quickPopup(
        tx("Se requiere ffmpeg", "ffmpeg Required"),
        tx("Para mezclar y exportar mashups se necesita el <cy>conversor de audio ffmpeg</c>.\n"
           "<cl>~80 MB, descarga unica.</c>\n\n"
           "¿Quieres instalarlo ahora?",
           "Mixing and exporting mashups needs the <cy>ffmpeg audio converter</c>.\n"
           "<cl>~80 MB, one-time download.</c>\n\n"
           "Do you want to install it now?"),
        tx("Cancelar", "Cancel"),
        tx("Instalar", "Install"),
        [weakThis, ready](FLAlertLayer*, bool accepted) {
            if (!accepted) return;
            auto self = weakThis.lock();
            if (!self || self->m_closing) return;

            ToolInstallPopupConfig cfg;
            cfg.popupW = 420.f;
            cfg.popupH = 230.f;
            cfg.title = tx("Instalando ffmpeg", "Installing ffmpeg");
            cfg.infoTitle = "ffmpeg";
            cfg.infoBody = tx(
                "ffmpeg es el <cy>conversor de audio</c> que usa Paimbnails para mezclar canciones. "
                "Se descarga <cg>una vez</c> (~80 MB) y se guarda junto al mod.",
                "ffmpeg is the <cy>audio converter</c> Paimbnails uses to mix songs. "
                "It downloads <cg>once</c> (~80 MB) and is kept bundled with the mod.");
            cfg.headline = tx(
                "Descargando conversor de audio (una vez, ~80 MB)",
                "Downloading audio converter (one-time, ~80 MB)");
            cfg.barW = 340.f;
            cfg.fillColor = {180, 140, 255, 255};
            cfg.successMessage = tx("ffmpeg instalado - continuando...", "ffmpeg installed - continuing...");
            cfg.pathLimit = 62;

            auto popup = ToolInstallPopupBase::createForTool(
                cfg, FfmpegBootstrap::get(),
                [weakThis, ready](bool ok) {
                    if (!ok) return;
                    auto self2 = weakThis.lock();
                    if (!self2 || self2->m_closing) return;
                    self2->reprobeEstimatedClips();
                    if (ready && *ready) (*ready)();
                });
            if (popup) popup->show();
        }
    ).showInstant();
}

void MashupStudioLayer::onPreview() {
    if (m_previewState != PreviewState::Idle) {
        stopPreview(false);
        return;
    }
    if (mashupActiveClipCount(m_project) <= 0) {
        setStatus(tx("Agrega al menos un clip audible.", "Add at least one audible clip."), ui::palette::warning);
        Notification::create(tx("Agrega al menos un clip audible.", "Add at least one audible clip."),
            NotificationIcon::Warning)->show();
        return;
    }
    WeakRef<MashupStudioLayer> weak = this;
    ensureFfmpeg([weak] {
        auto self = weak.lock();
        if (!self || self->m_closing) return;
        if (self->m_previewState == PreviewState::Idle) self->startPreviewRender();
    });
}

void MashupStudioLayer::onExport() {
    if (mashupActiveClipCount(m_project) <= 0) {
        setStatus(tx("Agrega al menos un clip audible.", "Add at least one audible clip."), ui::palette::warning);
        Notification::create(tx("Agrega al menos un clip audible.", "Add at least one audible clip."),
            NotificationIcon::Warning)->show();
        return;
    }
    WeakRef<MashupStudioLayer> weak = this;
    ensureFfmpeg([weak] {
        auto self = weak.lock();
        if (!self || self->m_closing) return;
        if (auto* popup = MashupExportPopup::create(self->m_project, false, [weak] {
            auto self2 = weak.lock();
            if (!self2 || self2->m_closing) return;
            self2->rebuildLibraryRows();
            self2->rebuildSourceList();
        })) popup->show();
    });
}

// ---------------------------------------------------------------- draft

std::filesystem::path MashupStudioLayer::draftPath() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "menu-music" / "mashup-draft.json";
}

std::filesystem::path MashupStudioLayer::projectsDir() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "menu-music" / "mashup-projects";
}

std::string MashupStudioLayer::serializeProjectJson(MashupProject const& project) {
    matjson::Value root = matjson::Value::object();
    root["version"] = 2;
    root["name"] = project.name;
    root["masterVolume"] = static_cast<double>(project.masterVolume);
    root["normalize"] = project.normalize;
    root["masterFadeInMs"] = project.masterFadeInMs;
    root["masterFadeOutMs"] = project.masterFadeOutMs;

    auto clips = matjson::Value::array();
    for (auto const& clip : project.clips) {
        matjson::Value item = matjson::Value::object();
        item["id"] = clip.id;
        item["path"] = clip.sourcePath;
        item["title"] = clip.title;
        item["offsetMs"] = clip.offsetMs;
        item["sourceDurationMs"] = clip.sourceDurationMs;
        item["trimStartMs"] = clip.trimStartMs;
        item["lengthMs"] = clip.lengthMs;
        item["volume"] = static_cast<double>(clip.volume);
        item["pan"] = static_cast<double>(clip.pan);
        item["fadeInMs"] = clip.fadeInMs;
        item["fadeOutMs"] = clip.fadeOutMs;
        item["speed"] = static_cast<double>(clip.speed);
        item["pitchSemitones"] = static_cast<double>(clip.pitchSemitones);
        item["bassDb"] = static_cast<double>(clip.bassDb);
        item["trebleDb"] = static_cast<double>(clip.trebleDb);
        item["echoMs"] = clip.echoMs;
        item["reverb"] = clip.reverb;
        item["lowPassHz"] = clip.lowPassHz;
        item["highPassHz"] = clip.highPassHz;
        item["muted"] = clip.muted;
        item["solo"] = clip.solo;
        item["durationEstimated"] = clip.durationEstimated;
        clips.push(item);
    }
    root["clips"] = clips;
    return root.dump();
}

bool MashupStudioLayer::deserializeProjectJson(std::string const& jsonText, MashupProject& outProject) {
    auto parsed = matjson::parse(jsonText);
    if (!parsed.isOk()) return false;
    auto root = parsed.unwrap();
    if (!root.isObject()) return false;

    outProject = MashupProject{};
    if (root.contains("name")) {
        auto name = root["name"].asString();
        if (name && !name.unwrap().empty()) outProject.name = name.unwrap();
    }
    outProject.masterVolume = std::clamp(paimon::json::floatOr(root["masterVolume"], 1.f), 0.f, 2.f);
    outProject.normalize = root["normalize"].asBool().unwrapOr(false);
    outProject.masterFadeInMs = paimon::json::integerOr<int>(root["masterFadeInMs"], 0);
    outProject.masterFadeOutMs = paimon::json::integerOr<int>(root["masterFadeOutMs"], 0);

    std::uint64_t nextAutoId = 1;
    if (auto clipsRes = root["clips"].asArray()) {
        for (auto const& item : clipsRes.unwrap()) {
            if (!item.isObject()) continue;
            MashupClip clip;
            clip.id = item["id"].asString().unwrapOr("");
            clip.sourcePath = item["path"].asString().unwrapOr("");
            if (clip.sourcePath.empty()) continue;
            if (clip.id.empty()) clip.id = fmt::format("clip{}", nextAutoId++);
            clip.title = item["title"].asString().unwrapOr(stemLabel(clip.sourcePath));
            clip.offsetMs = paimon::json::integerOr<int>(item["offsetMs"], 0);
            clip.sourceDurationMs = paimon::json::integerOr<int>(item["sourceDurationMs"], 0);
            clip.trimStartMs = paimon::json::integerOr<int>(item["trimStartMs"], 0);
            clip.lengthMs = paimon::json::integerOr<int>(item["lengthMs"], 0);
            clip.volume = paimon::json::floatOr(item["volume"], 1.f);
            clip.pan = paimon::json::floatOr(item["pan"], 0.f);
            clip.fadeInMs = paimon::json::integerOr<int>(item["fadeInMs"], 0);
            clip.fadeOutMs = paimon::json::integerOr<int>(item["fadeOutMs"], 0);
            clip.speed = paimon::json::floatOr(item["speed"], 1.f);
            clip.pitchSemitones = paimon::json::floatOr(item["pitchSemitones"], 0.f);
            clip.bassDb = paimon::json::floatOr(item["bassDb"], 0.f);
            clip.trebleDb = paimon::json::floatOr(item["trebleDb"], 0.f);
            clip.echoMs = paimon::json::integerOr<int>(item["echoMs"], 0);
            clip.reverb = item["reverb"].asBool().unwrapOr(false);
            clip.lowPassHz = paimon::json::integerOr<int>(item["lowPassHz"], 0);
            clip.highPassHz = paimon::json::integerOr<int>(item["highPassHz"], 0);
            clip.muted = item["muted"].asBool().unwrapOr(false);
            clip.solo = item["solo"].asBool().unwrapOr(false);
            clip.durationEstimated = item["durationEstimated"].asBool().unwrapOr(false);
            clampMashupClip(clip);
            outProject.clips.push_back(std::move(clip));
        }
    }
    clampMashupProject(outProject);
    return true;
}

std::string MashupStudioLayer::serializeDraftJson() const {
    return serializeProjectJson(m_project);
}

void MashupStudioLayer::loadDraft() {
    m_project = MashupProject{};
    m_selectedClip = -1;
    m_timelineRowOffset = 0;

    auto data = geode::utils::file::readString(paimon::paths::toSdkPath(draftPath()));
    if (!data) return;
    if (deserializeProjectJson(data.unwrap(), m_project)) {
        m_clipCounter = static_cast<std::uint64_t>(m_project.clips.size());
    }
}

void MashupStudioLayer::markDraftDirty() {
    m_draftDirty = true;
    m_draftSaveTimer = 0.7f;
}

void MashupStudioLayer::saveDraftNow() {
    m_draftDirty = false;
    m_draftSaveTimer = 0.f;
    auto const path = draftPath();
    std::string text = serializeDraftJson();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    bool const spawned = paimon::ThreadTracker::get().spawn([path, text = std::move(text)]() mutable {
        paimon::file::writeAtomically(path, text);
    });
    if (!spawned) {
        paimon::file::writeAtomically(path, serializeDraftJson());
    }
}

void MashupStudioLayer::writeDraftInline() {
    m_draftDirty = false;
    m_draftSaveTimer = 0.f;
    auto const path = draftPath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    paimon::file::writeAtomically(path, serializeDraftJson());
}

// ---------------------------------------------------------------- preview

void MashupStudioLayer::refreshPreviewButton() {
    if (!m_previewBtn) return;
    bool const idle = m_previewState == PreviewState::Idle;
    updateButtonInPlace(
        m_previewBtn,
        idle ? tx("Probar", "Preview") : tx("Parar", "Stop"),
        idle ? ui::Btn::Cyan : ui::Btn::Red);
}

void MashupStudioLayer::cleanupPreviewFiles() {
    auto const dir = mashupPreviewDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    paimon::paths::forEachDirectoryEntry(dir, [](std::filesystem::directory_entry const& entry) {
        std::error_code rmEc;
        if (entry.is_regular_file(rmEc) && !rmEc) std::filesystem::remove(entry.path(), rmEc);
    });
}

void MashupStudioLayer::pauseBackgroundMusicForPreview() {
    if (m_pausedViaPlayer || m_pausedBgChannel) return;
    auto& player = MenuMusicPlayer::get();
    if (player.isManagingPlayback() && !player.isPaused()) {
        player.pause();
        m_pausedViaPlayer = true;
        return;
    }
    if (auto* ch = paimon::audio::mainMusicChannel()) {
        bool paused = false;
        if (ch->getPaused(&paused) == FMOD_OK && !paused) {
            paimon::audio::setMusicChannelPaused(ch, true);
            m_pausedBgChannel = ch;
        }
    }
}

void MashupStudioLayer::restoreBackgroundMusicAfterPreview() {
    if (m_pausedViaPlayer) {
        m_pausedViaPlayer = false;
        MenuMusicPlayer::get().resume();
    }
    if (m_pausedBgChannel) {
        paimon::audio::setMusicChannelPaused(m_pausedBgChannel, false);
        m_pausedBgChannel = nullptr;
    }
}

void MashupStudioLayer::invalidatePreviewCache() {
    if (!m_previewCachePath.empty()) {
        std::error_code ec;
        std::filesystem::remove(paimon::paths::fromUtf8(m_previewCachePath), ec);
        m_previewCachePath.clear();
    }
    m_previewCacheSignature.clear();
}

bool MashupStudioLayer::playCachedPreviewFile(std::string const& filePath, int startMs) {
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) {
        setStatus(tx("Audio del juego no disponible.", "Game audio unavailable."), ui::palette::danger);
        return false;
    }
    FMOD::Sound* sound = nullptr;
    FMOD_RESULT res = engine->m_system->createSound(filePath.c_str(),
        FMOD_DEFAULT | FMOD_CREATESTREAM, nullptr, &sound);
    if (res != FMOD_OK || !sound) {
        res = engine->m_system->createSound(filePath.c_str(), FMOD_DEFAULT, nullptr, &sound);
    }
    if (res != FMOD_OK || !sound) {
        setStatus(tx("No se pudo abrir el preview.", "Could not open the preview file."), ui::palette::danger);
        return false;
    }
    FMOD::Channel* channel = nullptr;
    if (engine->m_system->playSound(sound, nullptr, true, &channel) != FMOD_OK || !channel) {
        sound->release();
        setStatus(tx("No se pudo reproducir el preview.", "Could not play the preview."), ui::palette::danger);
        return false;
    }
    float const vol = engine->m_musicVolume > 0.01f ? engine->m_musicVolume : 0.6f;
    channel->setVolume(vol);

    int const totalMs = static_cast<int>(std::lround(currentProjectDurationMs()));
    int const safeStart = (startMs > 0 && (totalMs <= 0 || startMs < totalMs - 200)) ? startMs : 0;
    if (safeStart > 0) {
        channel->setPosition(static_cast<unsigned int>(safeStart), FMOD_TIMEUNIT_MS);
    }

    pauseBackgroundMusicForPreview();
    channel->setPaused(false);
    m_previewSound = sound;
    m_previewChannel = channel;
    m_previewFilePath = filePath;
    m_previewState = PreviewState::Playing;
    m_playheadMs = safeStart;
    refreshPreviewButton();
    redrawPlayhead();
    setStatus(tx("Reproduciendo preview...", "Playing preview..."), ui::palette::success);
    return true;
}

void MashupStudioLayer::startPreviewRender() {
    if (m_previewState != PreviewState::Idle) return;

    MashupProject out = m_project;
    clampMashupProject(out);
    if (mashupActiveClipCount(out) <= 0) {
        setStatus(tx("Agrega al menos un clip audible.", "Add at least one audible clip."), ui::palette::warning);
        return;
    }

    std::string const sig = mashupProjectMixSignature(out);
    if (!m_previewCachePath.empty() && m_previewCacheSignature == sig &&
        regularFileExists(paimon::paths::fromUtf8(m_previewCachePath))) {
        playCachedPreviewFile(m_previewCachePath, m_playheadMs);
        return;
    }

    auto const dir = mashupPreviewDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        setStatus(tx("No se pudo crear la carpeta de preview.", "Could not create preview folder."), ui::palette::danger);
        return;
    }
    invalidatePreviewCache();
    cleanupPreviewFiles();

    auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto path = dir / paimon::paths::fromUtf8(fmt::format("preview-{}.mp3", stamp));
    m_previewFilePath = paimon::paths::toUtf8(path);
    ++m_previewGeneration;
    std::uint64_t const generation = m_previewGeneration;
    m_previewState = PreviewState::Rendering;
    refreshPreviewButton();
    setStatus(tx("Renderizando preview...", "Rendering preview..."), ui::palette::gold);

    WeakRef<MashupStudioLayer> weak = this;
    m_previewHandle = mashupRenderAsync(
        std::move(out), path, MashupFormat::Mp3, 192,
        [weak, generation](MashupRenderProgress progress) {
            auto self = weak.lock();
            if (!self || self->m_previewGeneration != generation ||
                self->m_previewState != PreviewState::Rendering) return;
            auto text = fmt::format(fmt::runtime(tx("Preview... {:.0f}%", "Preview... {:.0f}%")),
                progress.percent * 100.f);
            self->setStatus(text, ui::palette::gold);
        },
        [weak, generation, previewPath = m_previewFilePath, sig](MashupRenderResult result) {
            auto self = weak.lock();
            if (!self || self->m_previewGeneration != generation) return;
            self->m_previewHandle.reset();
            if (self->m_previewState != PreviewState::Rendering) return;

            if (!result.success) {
                self->m_previewState = PreviewState::Idle;
                self->refreshPreviewButton();
                self->m_previewFilePath.clear();
                std::string error = result.cancelled
                    ? tx("Preview cancelada.", "Preview cancelled.")
                    : (result.error.empty() ? tx("No se pudo crear el preview.", "Could not render preview.") : result.error);
                self->setStatus(error, result.cancelled ? ui::palette::muted : ui::palette::danger);
                if (!result.cancelled) Notification::create(error, NotificationIcon::Error, 4.f)->show();
                return;
            }

            self->m_previewCachePath = previewPath;
            self->m_previewCacheSignature = sig;
            if (!self->playCachedPreviewFile(previewPath, self->m_playheadMs)) {
                self->m_previewState = PreviewState::Idle;
                self->refreshPreviewButton();
            }
        });
}

void MashupStudioLayer::stopPreviewIfNeeded() {
    invalidatePreviewCache();
    if (m_previewState != PreviewState::Idle) stopPreview(false);
}

void MashupStudioLayer::stopPreview(bool natural) {
    ++m_previewGeneration;
    if (m_previewHandle) {
        m_previewHandle->cancel();
        m_previewHandle.reset();
    }
    if (m_previewChannel) {
        bool playing = false;
        if (m_previewChannel->isPlaying(&playing) == FMOD_OK && playing) m_previewChannel->stop();
        m_previewChannel = nullptr;
    }
    if (m_previewSound) {
        m_previewSound->release();
        m_previewSound = nullptr;
    }
    restoreBackgroundMusicAfterPreview();
    bool const wasActive = m_previewState != PreviewState::Idle;
    m_previewState = PreviewState::Idle;
    if (natural) m_playheadMs = 0;
    refreshPreviewButton();
    redrawPlayhead();
    if (wasActive && !m_closing) {
        setStatus(natural ? tx("Preview terminado.", "Preview finished.") : tx("Listo.", "Ready."), ui::palette::muted);
    }
}

} // namespace paimon::menumusic
