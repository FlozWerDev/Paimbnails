#include "ObsStudioPopup.hpp"
#include "ObsNodeInspectorPopup.hpp"
#include "../ObsManager.hpp"
#include "../audio/ObsAudioEngine.hpp"
#include "../core/ObsCapabilities.hpp"
#include "../encode/ObsEncoderSession.hpp"
#include "../webcam/ObsWebcamSource.hpp"
#include "../../../features/menu-music/services/FfmpegBootstrap.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/utils/file.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::obs {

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

constexpr ccColor4B kListColor {191, 114, 62, 255};
constexpr ccColor4B kRowDark   {161, 88, 44, 255};
constexpr ccColor4B kRowLight  {194, 114, 62, 255};
constexpr ccColor4B kRowLine   {0, 0, 0, 55};

std::string tr(char const* es, char const* en) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH ? es : en;
}

std::string fmtDuration(double sec) {
    int t = std::max(0, static_cast<int>(sec));
    int h = t / 3600;
    int m = (t % 3600) / 60;
    int s = t % 60;
    if (h > 0) return fmt::format("{:02}:{:02}:{:02}", h, m, s);
    return fmt::format("{:02}:{:02}", m, s);
}

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, paimon::ui::Btn activeSkin) {
    if (!item) return;
    item->setEnabled(enabled);
    float const baseScale = item->m_baseScale;
    paimon::ui::setButtonSkin(item, enabled ? activeSkin : paimon::ui::Btn::Gray);
    if (auto* btn = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (btn->m_label) {
            btn->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

class ObsClippedMenu : public CCMenu {
public:
    static ObsClippedMenu* create(CCNode* viewport) {
        auto* ret = new ObsClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !isVisible()) return false;
        if (auto vp = m_viewport.lock()) {
            for (CCNode* cur = vp; cur; cur = cur->getParent()) {
                if (!cur->isVisible()) return false;
            }
            auto pt = touch->getLocation();
            auto bl = vp->convertToWorldSpace({0.f, 0.f});
            auto trPt = vp->convertToWorldSpace(vp->getContentSize());
            float minX = std::min(bl.x, trPt.x), maxX = std::max(bl.x, trPt.x);
            float minY = std::min(bl.y, trPt.y), maxY = std::max(bl.y, trPt.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    WeakRef<CCNode> m_viewport;
};

enum class AudioTrackKind {
    Game,
    Mic,
    Desktop,
};

ObsAudioTrackConfig& resolveTrack(ObsAudioConfig& audio, AudioTrackKind kind) {
    switch (kind) {
        case AudioTrackKind::Game: return audio.game;
        case AudioTrackKind::Mic: return audio.mic;
        case AudioTrackKind::Desktop: return audio.desktop;
    }
    return audio.game;
}

CCLayerColor* makeStripeRow(CCNode* content, float& cursorY, float rowH, int index) {
    cursorY -= rowH;
    auto* row = CCLayerColor::create((index % 2 == 0) ? kRowDark : kRowLight, kListW, rowH);
    row->setAnchorPoint({0.f, 0.f});
    row->setPosition({0.f, cursorY});
    content->addChild(row);
    auto* line = CCLayerColor::create(kRowLine, kListW, 1.f);
    line->setPosition({0.f, 0.f});
    row->addChild(line);
    return row;
}

void addRowText(CCNode* row, std::string const& title, std::string const& sub, float rowH, float maxW = 245.f) {
    auto* t = CCLabelBMFont::create(title.c_str(), "bigFont.fnt");
    t->setScale(0.32f);
    t->setAnchorPoint({0.f, 0.5f});
    t->setPosition({8.f, sub.empty() ? rowH * 0.5f : rowH * 0.5f + 5.5f});
    paimon::ui::shrinkLabelToFit(t, maxW);
    row->addChild(t);

    if (!sub.empty()) {
        auto* s = CCLabelBMFont::create(sub.c_str(), "goldFont.fnt");
        s->setScale(0.28f);
        s->setAnchorPoint({0.f, 0.5f});
        s->setPosition({8.f, rowH * 0.5f - 6.5f});
        paimon::ui::shrinkLabelToFit(s, maxW);
        row->addChild(s);
    }
}

void addSectionRow(CCNode* content, float& cursorY, std::string const& title, int& idx) {
    auto* row = makeStripeRow(content, cursorY, 20.f, idx++);
    auto* lbl = CCLabelBMFont::create(title.c_str(), "goldFont.fnt");
    lbl->setScale(0.38f);
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({8.f, 10.f});
    row->addChild(lbl);
}

} // namespace

// Lightweight GL preview node inside the summary inset & large preview modal.
class ObsPreviewQuadNode : public CCNode {
public:
    static ObsPreviewQuadNode* create(float w, float h) {
        auto* ret = new ObsPreviewQuadNode();
        if (ret && ret->init()) {
            ret->setContentSize({w, h});
            ret->setAnchorPoint({0.5f, 0.5f});
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    void draw() override {
        CCNode::draw();
        GLuint tex = ObsManager::get().previewTexture();
        auto sz = getContentSize();

        if (!tex) {
            ccDrawSolidRect({0.f, 0.f}, sz, {0.06f, 0.08f, 0.12f, 1.f});
            return;
        }

        ccGLBindTexture2D(tex);
        auto* prog = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTexture);
        if (!prog) return;
        prog->use();
        prog->setUniformsForBuiltins();
        ccGLEnableVertexAttribs(kCCVertexAttribFlag_Position | kCCVertexAttribFlag_TexCoords);

#if CC_TEXTURE_ATLAS_USE_VAO
        ccGLBindVAO(0);
#endif
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        float verts[8] = {0.f, 0.f, sz.width, 0.f, 0.f, sz.height, sz.width, sz.height};
        float uvs[8]   = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f};
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE, 0, verts);
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, 0, uvs);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
};

// Large Live Preview Modal (opened by clicking the Zone 1 preview thumbnail).
class ObsPreviewPopup : public PaimonPopup {
public:
    static ObsPreviewPopup* create() {
        auto* ret = new ObsPreviewPopup();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    bool init() override {
        if (!PaimonPopup::init(420.f, 270.f)) return false;
        this->setID("paimon-obs-preview-popup"_spr);
        paimon::markDynamicPopup(this);
        this->setTitle(tr("Vista Previa en Vivo (OBS)", "Live OBS Preview").c_str(), "goldFont.fnt", 0.62f, 18.f);

        auto* main = m_mainLayer;
        auto* inset = paimon::ui::makeInset({364.f, 178.f}, 110);
        inset->setPosition({28.f, 52.f});
        main->addChild(inset, 2);

        bool const shorts = ObsManager::get().config().video.verticalShortsMode;
        float qw = shorts ? 96.f : 306.f;
        float qh = shorts ? 170.f : 172.f;
        auto* quad = ObsPreviewQuadNode::create(qw, qh);
        quad->setPosition({210.f, 141.f});
        main->addChild(quad, 3);

        m_infoLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_infoLabel->setAnchorPoint({0.f, 0.5f});
        m_infoLabel->setPosition({28.f, 25.f});
        m_infoLabel->setScale(0.38f);
        main->addChild(m_infoLabel, 4);

        auto* menu = paimon::ui::makeZeroMenu("obs-preview-scenes"_spr);
        main->addChild(menu, 4);
        std::vector<CCMenuItem*> btns;
        WeakRef<ObsPreviewPopup> self = this;
        for (auto const& sc : ObsManager::get().config().scenes.scenes) {
            bool active = (sc.id == ObsManager::get().config().scenes.activeSceneId);
            std::string scId = sc.id;
            auto* b = paimon::ui::makeButton(
                sc.name.c_str(),
                [self, scId]() {
                    ObsManager::get().switchScene(scId);
                    ObsManager::get().saveConfig();
                },
                active ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray,
                60.f, 0.48f, "goldFont.fnt");
            menu->addChild(b);
            btns.push_back(b);
            if (btns.size() >= 4) break;
        }
        paimon::ui::layoutButtonRow(btns, 160.f, 392.f, 25.f, 4.f, paimon::ui::RowAlign::Right);

        this->scheduleUpdate();
        return true;
    }

    void update(float dt) override {
        PaimonPopup::update(dt);
        m_accum += dt;
        if (m_accum < 0.1f) return;
        m_accum = 0.f;
        if (m_infoLabel) {
            auto tel = ObsManager::get().snapshotTelemetry();
            m_infoLabel->setString(fmt::format(
                "{} | {:.0f} fps | {:.0f} kbps",
                tel.activeStatusText, tel.encodedFps, tel.currentBitrateKbps
            ).c_str());
            paimon::ui::shrinkLabelToFit(m_infoLabel, 130.f);
        }
    }

private:
    CCLabelBMFont* m_infoLabel = nullptr;
    float m_accum = 0.f;
};

constexpr char const* kExperimentalNoticeKey = "obs-experimental-notice-dismissed";
bool s_hubObsNoticeAcknowledged = false;
paimon::SafeNodeHandle<PaimonPopup>& s_experimentalNotice = *new paimon::SafeNodeHandle<PaimonPopup>();

class ObsExperimentalNoticePopup : public PaimonPopup {
public:
    static ObsExperimentalNoticePopup* create(std::function<void()> onProceed) {
        auto* ret = new ObsExperimentalNoticePopup();
        if (ret && ret->init(std::move(onProceed))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    bool init(std::function<void()> onProceed) {
        constexpr float kW = 380.f;
        constexpr float kH = 215.f;
        constexpr float kInnerW = 336.f;
        constexpr float kLeft = (kW - kInnerW) * 0.5f; // 22.f
        constexpr float kSummaryH = 32.f;
        constexpr float kSummaryY = 142.f;
        constexpr float kWellY = 52.f;
        constexpr float kWellH = 82.f;
        constexpr float kFooterY = 26.f;

        if (!PaimonPopup::init(kW, kH)) return false;
        m_onProceed = std::move(onProceed);
        this->setID("paimon-obs-experimental-popup"_spr);
        paimon::markDynamicPopup(this);
        this->setTitle(tr("OBS Experimental", "Experimental OBS").c_str(), "goldFont.fnt", 0.66f, 20.f);

        auto* main = m_mainLayer;

        // Zone 1: Top Summary Inset
        auto* summary = paimon::ui::makeInset({kInnerW, kSummaryH}, 85);
        summary->setPosition({kLeft, kSummaryY});
        main->addChild(summary, 2);

        float textLeft = 12.f;
        CCSprite* icon = paimon::SpriteHelper::safeCreateWithFrameName("exMark_001.png");
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_infoIcon_001.png");
        if (icon) {
            float rawH = std::max(icon->getContentSize().height, 1.f);
            icon->setScale(std::min(1.f, 18.f / rawH));
            icon->setPosition({20.f, kSummaryH * 0.5f});
            summary->addChild(icon, 3);
            textLeft = 36.f;
        }

        if (auto* sub = CCLabelBMFont::create(
                tr("Funcion en desarrollo", "Work in progress").c_str(), "bigFont.fnt")) {
            sub->setAnchorPoint({0.f, 0.5f});
            sub->setPosition({textLeft, kSummaryH * 0.5f});
            sub->setScale(0.42f);
            sub->setColor({255, 175, 75});
            paimon::ui::shrinkLabelToFit(sub, kInnerW - textLeft - 12.f);
            summary->addChild(sub, 3);
        }

        // Zone 3: Content Well
        auto* well = CCLayerColor::create(kListColor, kInnerW, kWellH);
        well->setPosition({kLeft, kWellY});
        main->addChild(well, 2);

        if (auto* borders = geode::ListBorders::create()) {
            borders->setContentSize({kInnerW, kWellH});
            borders->setPosition({kW * 0.5f, kWellY + kWellH * 0.5f});
            main->addChild(borders, 5);
        }

        auto bodyText = tr(
            "OBS Studio es una funcion experimental y todavia no esta terminada.\n\n"
            "Algunas opciones pueden fallar, cambiar o estar incompletas mientras seguimos trabajandolo.",
            "OBS Studio is an experimental feature and is not finished yet.\n\n"
            "Some options may fail, change, or be incomplete while it is still in development.");
        if (auto* body = CCLabelBMFont::create(
                bodyText.c_str(), "chatFont.fnt", 312.f / 0.68f, kCCTextAlignmentCenter)) {
            body->setScale(0.68f);
            float rawH = body->getContentSize().height;
            if (rawH * 0.68f > 72.f && rawH > 1.f) {
                body->setScale(std::min(0.68f, 72.f / rawH));
            }
            body->setColor({255, 255, 255});
            body->setPosition({kW * 0.5f, kWellY + kWellH * 0.5f});
            main->addChild(body, 3);
        }

        // Zone 4: Footer
        auto* menu = paimon::ui::makeZeroMenu("obs-experimental-footer"_spr);
        main->addChild(menu, 6);

        WeakRef<ObsExperimentalNoticePopup> self = this;
        auto* dontShowBtn = paimon::ui::makeButton(
            tr("No mostrar de nuevo", "Don't show again").c_str(),
            [self] {
                Mod::get()->setSavedValue<bool>(kExperimentalNoticeKey, true);
                if (auto p = self.lock()) {
                    p->finishAndClose();
                }
            },
            paimon::ui::Btn::Gray, 186.f, 0.56f, "bigFont.fnt");
        if (dontShowBtn) {
            dontShowBtn->setPosition({128.f, kFooterY});
            menu->addChild(dontShowBtn);
        }

        auto* okBtn = paimon::ui::makeButton(
            "OK",
            [self] {
                if (auto p = self.lock()) {
                    p->finishAndClose();
                }
            },
            paimon::ui::Btn::Green, 96.f, 0.66f, "goldFont.fnt");
        if (okBtn) {
            okBtn->setPosition({294.f, kFooterY});
            menu->addChild(okBtn);
        }

        return true;
    }

    void onClose(CCObject* sender) override {
        if (s_experimentalNotice.lock().data() == this) {
            s_experimentalNotice = nullptr;
        }
        m_onProceed = nullptr;
        PaimonPopup::onClose(sender);
    }

private:
    void finishAndClose() {
        Ref<ObsExperimentalNoticePopup> guard = this;
        auto cb = std::move(m_onProceed);
        m_onProceed = nullptr;
        this->onClose(nullptr);
        if (cb) cb();
    }

    std::function<void()> m_onProceed;
};

bool isExperimentalNoticeDismissed() {
    auto* mod = Mod::get();
    return mod && mod->getSavedValue<bool>(kExperimentalNoticeKey, false);
}

void markHubObsNoticeAcknowledged(bool acknowledged) {
    s_hubObsNoticeAcknowledged = acknowledged;
}

void showExperimentalNoticeIfNeeded(std::function<void()> onProceed) {
    if (isExperimentalNoticeDismissed()) {
        if (onProceed) onProceed();
        return;
    }
    if (auto existing = s_experimentalNotice.lock(); existing && existing->getParent()) {
        return;
    }
    if (auto* popup = ObsExperimentalNoticePopup::create(std::move(onProceed))) {
        s_experimentalNotice = popup;
        popup->show();
    } else if (onProceed) {
        onProceed();
    }
}

ObsStudioPopup* ObsStudioPopup::s_instance = nullptr;

ObsStudioPopup* ObsStudioPopup::create(Tab initialTab) {
    auto* ret = new ObsStudioPopup();
    if (ret && ret->init(initialTab)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void ObsStudioPopup::open(Tab initialTab, bool bypassIfHubAcknowledged) {
    if (s_instance) return;
    auto openNow = [initialTab] {
        if (s_instance) return;
        if (auto* p = ObsStudioPopup::create(initialTab)) {
            p->show();
        }
    };
    if (isExperimentalNoticeDismissed() || (bypassIfHubAcknowledged && s_hubObsNoticeAcknowledged)) {
        openNow();
        return;
    }
    showExperimentalNoticeIfNeeded(std::move(openNow));
}

void ObsStudioPopup::toggle(Tab initialTab) {
    if (s_instance) {
        if (s_instance->getParent()) {
            s_instance->onClose(nullptr);
            return;
        }
        s_instance = nullptr;
    }
    ObsStudioPopup::open(initialTab);
}

bool ObsStudioPopup::init(Tab initialTab) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    s_instance = this;
    m_tab = initialTab;
    this->setID("paimon-obs-studio-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle("Paimon OBS Studio", "goldFont.fnt", 0.68f, 20.f);
    this->addInfoButton(
        "Paimon OBS Studio",
        tr("Suite completa tipo <cy>OBS</c> multiplataforma:\n"
           "- <cg>Grabar</c> por GPU (NVENC/AMF/QSV/VideoToolbox/MediaCodec/MF)\n"
           "- <cp>Transmitir</c> en vivo RTMP/RTMPS/SRT con auto-reconexion\n"
           "- <cb>Clips Inteligentes</c> en RAM con miniatura y triggers\n"
           "- <co>Quitar UI una por una</c> sin ocultarla en tu pantalla",
           "Full cross-platform <cy>OBS-style suite</c> inside GD:\n"
           "- <cg>Record</c> with GPU encoders (NVENC/AMF/QSV/VideoToolbox/MediaCodec/MF)\n"
           "- <cp>Stream</c> live via RTMP/RTMPS/SRT with auto-reconnect\n"
           "- <cb>Smart Clips</c> from RAM with thumbnails & auto-triggers\n"
           "- <co>Per-element UI Removal</c> without hiding your HUD")
    );

    ObsManager::get().setStudioOpen(true);

    auto* main = m_mainLayer;

    // Zone 1: Top Summary Inset (384 x 38)
    auto* summary = paimon::ui::makeInset({kListW, kSummaryH}, 85);
    summary->setPosition({kLeftX, kSummaryY});
    main->addChild(summary, 2);

    m_previewNode = ObsPreviewQuadNode::create(56.f, 32.f);
    auto* previewMenu = paimon::ui::makeZeroMenu("obs-preview-btn-menu"_spr);
    summary->addChild(previewMenu, 2);
    auto* previewBtn = CCMenuItemExt::createSpriteExtra(
        m_previewNode,
        [](CCMenuItemSpriteExtra*) {
            if (auto* p = ObsPreviewPopup::create()) p->show();
        }
    );
    previewBtn->setPosition({33.f, kSummaryH * 0.5f});
    previewMenu->addChild(previewBtn);

    m_summaryTitle = CCLabelBMFont::create("IDLE", "bigFont.fnt");
    m_summaryTitle->setAnchorPoint({0.f, 0.5f});
    m_summaryTitle->setPosition({68.f, 25.f});
    m_summaryTitle->setScale(0.45f);
    m_summaryTitle->setColor({95, 230, 255});
    summary->addChild(m_summaryTitle, 2);

    m_summarySub = CCLabelBMFont::create("1080p60 | Auto", "goldFont.fnt");
    m_summarySub->setAnchorPoint({0.f, 0.5f});
    m_summarySub->setPosition({68.f, 11.f});
    m_summarySub->setScale(0.35f);
    summary->addChild(m_summarySub, 2);

    m_chipRight1 = CCLabelBMFont::create("0 fps", "bigFont.fnt");
    m_chipRight1->setAnchorPoint({1.f, 0.5f});
    m_chipRight1->setPosition({kListW - 8.f, 25.f});
    m_chipRight1->setScale(0.35f);
    summary->addChild(m_chipRight1, 2);

    m_chipRight2 = CCLabelBMFont::create("0.0 ms", "goldFont.fnt");
    m_chipRight2->setAnchorPoint({1.f, 0.5f});
    m_chipRight2->setPosition({kListW - 8.f, 11.f});
    m_chipRight2->setScale(0.32f);
    summary->addChild(m_chipRight2, 2);

    // Zone 2: Toolbar Host
    m_toolbarHost = CCNode::create();
    m_toolbarHost->setPosition({0.f, 0.f});
    main->addChild(m_toolbarHost, 4);

    // Zone 3: Content Well
    auto* well = CCLayerColor::create(kListColor, kListW, kListH);
    well->setPosition({kLeftX, kListY});
    main->addChild(well, 2);

    m_bodyHost = CCNode::create();
    m_bodyHost->setContentSize({kListW, kListH});
    m_bodyHost->setPosition({kLeftX, kListY});
    main->addChild(m_bodyHost, 3);

    auto* borders = geode::ListBorders::create();
    borders->setContentSize({kListW, kListH});
    borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
    main->addChild(borders, 5);

    // Zone 4: Footer
    m_footerStatus = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerStatus->setAnchorPoint({0.f, 0.5f});
    m_footerStatus->setPosition({kLeftX + 2.f, kFooterY});
    m_footerStatus->setScale(0.38f);
    main->addChild(m_footerStatus, 4);

    m_footerHost = CCNode::create();
    m_footerHost->setPosition({0.f, 0.f});
    main->addChild(m_footerHost, 4);

    rebuildToolbar();
    rebuildTabBody(false);
    rebuildFooter();
    updateLiveMetersAndSummary();
    this->scheduleUpdate();
    return true;
}

void ObsStudioPopup::onEnter() {
    PaimonPopup::onEnter();
    if (m_uiBuilt) return;
    m_uiBuilt = true;
    rebuildToolbar();
    rebuildTabBody(false);
    rebuildFooter();
    updateLiveMetersAndSummary();
}

void ObsStudioPopup::syncTextInputsToConfig() {
    auto& cfg = ObsManager::get().config();
    if (m_streamUrlInput) cfg.stream.serverUrl = m_streamUrlInput->getString();
    if (m_streamKeyInput) cfg.stream.streamKey = m_streamKeyInput->getString();
}

void ObsStudioPopup::onStreamUrlChanged(std::string const& text) {
    ObsManager::get().config().stream.serverUrl = text;
}

void ObsStudioPopup::onStreamKeyChanged(std::string const& text) {
    ObsManager::get().config().stream.streamKey = text;
}

void ObsStudioPopup::switchTab(Tab tab) {
    if (!this->getParent() || !m_mainLayer) return;
    if (m_tab == tab) return;
    syncTextInputsToConfig();
    for (auto* inp : m_tabInputs) {
        if (inp) {
            inp->unfocus();
            inp->setEnabled(false);
        }
    }
    paimon::ui::detachGeodeTextInputsRecursive(m_bodyHost);
    m_streamUrlInput = nullptr;
    m_streamKeyInput = nullptr;
    m_tabInputs.clear();
    m_gameMeter = nullptr;
    m_micMeter = nullptr;
    m_deskMeter = nullptr;
    m_gameDbLbl = nullptr;
    m_micDbLbl = nullptr;
    m_deskDbLbl = nullptr;

    m_tab = tab;
    WeakRef<ObsStudioPopup> self = this;
    Loader::get()->queueInMainThread([self]() {
        if (auto p = self.lock()) {
            p->rebuildToolbar();
            p->rebuildTabBody(false);
        }
    });
}

void ObsStudioPopup::rebuildToolbar() {
    if (!this->getParent() || !m_mainLayer || !m_toolbarHost) return;
    m_toolbarHost->removeAllChildrenWithCleanup(true);
    auto* menu = paimon::ui::makeZeroMenu("obs-toolbar"_spr);
    m_toolbarHost->addChild(menu);

    struct TabDef { Tab t; char const* es; char const* en; float w; };
    static constexpr TabDef kTabs[] = {
        {Tab::Control,  "Control",   "Control",   68.f},
        {Tab::UiFilter, "Quitar UI", "UI Filter", 76.f},
        {Tab::Scenes,   "Escenas",   "Scenes",    70.f},
        {Tab::Clips,    "Clips",     "Clips",     66.f},
        {Tab::Output,   "Salida",    "Output",    76.f},
    };

    float x = kLeftX;
    float const gap = 7.f;
    WeakRef<ObsStudioPopup> self = this;
    for (auto const& td : kTabs) {
        auto skin = (m_tab == td.t) ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray;
        Tab target = td.t;
        auto* btn = paimon::ui::makeButton(
            tr(td.es, td.en).c_str(),
            [self, target]() {
                if (auto p = self.lock()) p->switchTab(target);
            },
            skin, td.w, 0.65f, "goldFont.fnt");
        btn->setPosition({x + td.w * 0.5f, kToolbarY});
        menu->addChild(btn);
        x += td.w + gap;
    }
}

void ObsStudioPopup::rebuildFooter() {
    if (!this->getParent() || !m_mainLayer || !m_footerHost) return;
    m_footerHost->removeAllChildrenWithCleanup(true);

    auto* menu = paimon::ui::makeZeroMenu("obs-footer-menu"_spr);
    m_footerHost->addChild(menu);

    auto tel = ObsManager::get().snapshotTelemetry();
    auto const& caps = platformCaps();
    m_lastRecState = tel.recording;
    m_lastStreamState = tel.streaming;
    m_lastReplayState = tel.replayActive;
    m_lastPausedState = tel.paused;
    m_lastReconnectingState = tel.reconnecting;

    WeakRef<ObsStudioPopup> self = this;

    auto* dirBtn = paimon::ui::makeButton(
        tr("Carpeta", "Folder").c_str(),
        []() {
            auto dir = ObsManager::get().config().video.outputDir.empty()
                ? ObsConfig::defaultRecordingsDir()
                : paimon::paths::fromUtf8(ObsManager::get().config().video.outputDir);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            geode::utils::file::openFolder(paimon::paths::toSdkPath(dir));
        },
        paimon::ui::Btn::Gray, 62.f, 0.58f, "goldFont.fnt");

    auto* clipBtn = paimon::ui::makeButton(
        "Clip",
        []() { ObsManager::get().saveManualSmartClip(); },
        paimon::ui::Btn::Blue, 50.f, 0.58f, "goldFont.fnt");
    setNativeButtonEnabled(clipBtn, tel.replayActive, paimon::ui::Btn::Blue);

    auto* liveBtn = paimon::ui::makeButton(
        tel.streaming ? "Stop Live" : "Stream",
        [self]() {
            ObsManager::get().toggleStreaming();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildFooter();
            });
        },
        tel.streaming ? paimon::ui::Btn::Red : paimon::ui::Btn::Cyan,
        68.f, 0.58f, "goldFont.fnt");
    setNativeButtonEnabled(liveBtn, caps.supportsStreaming, tel.streaming ? paimon::ui::Btn::Red : paimon::ui::Btn::Cyan);

    auto* recBtn = paimon::ui::makeButton(
        tel.recording ? "Stop REC" : "REC",
        [self]() {
            ObsManager::get().toggleRecording();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildFooter();
            });
        },
        tel.recording ? paimon::ui::Btn::Red : paimon::ui::Btn::Green,
        66.f, 0.58f, "goldFont.fnt");

    std::vector<CCMenuItem*> row = {dirBtn, clipBtn, liveBtn, recBtn};
    for (auto* item : row) menu->addChild(item);
    paimon::ui::layoutButtonRow(row, kLeftX + 120.f, kLeftX + kListW, kFooterY, 5.f, paimon::ui::RowAlign::Right);
}

void ObsStudioPopup::rebuildTabBody(bool preserveScroll) {
    if (!this->getParent() || !m_mainLayer || !m_bodyHost) return;
    syncTextInputsToConfig();

    float prevOffsetY = 0.f;
    bool hadPrevScroll = false;
    if (preserveScroll && m_scroll && m_scroll->m_contentLayer) {
        prevOffsetY = m_scroll->m_contentLayer->getPositionY();
        hadPrevScroll = true;
    }

    paimon::ui::detachGeodeTextInputsRecursive(m_bodyHost);
    m_streamUrlInput = nullptr;
    m_streamKeyInput = nullptr;
    m_tabInputs.clear();
    m_gameMeter = nullptr;
    m_micMeter = nullptr;
    m_deskMeter = nullptr;
    m_gameDbLbl = nullptr;
    m_micDbLbl = nullptr;
    m_deskDbLbl = nullptr;

    if (m_scrollbar) {
        m_scrollbar->removeFromParent();
        m_scrollbar = nullptr;
    }
    m_bodyHost->removeAllChildrenWithCleanup(true);
    m_scroll = nullptr;

    auto* scroll = geode::ScrollLayer::create({kListW, kListH});
    scroll->setAnchorPoint({0.f, 0.f});
    scroll->setPosition({0.f, 0.f});
    m_bodyHost->addChild(scroll, 1);
    m_scroll = scroll;

    auto* content = CCNode::create();
    float cursorY = 0.f;

    switch (m_tab) {
        case Tab::Control:  buildControlTab(content, cursorY); break;
        case Tab::UiFilter: buildUiFilterTab(content, cursorY); break;
        case Tab::Scenes:   buildScenesTab(content, cursorY); break;
        case Tab::Clips:    buildClipsTab(content, cursorY); break;
        case Tab::Output:   buildOutputTab(content, cursorY); break;
    }

    float const usedH = -cursorY;
    float const totalH = std::max(kListH, usedH);
    scroll->m_contentLayer->setContentSize({kListW, totalH});

    std::vector<geode::Ref<CCNode>> rows;
    if (auto* arr = content->getChildren()) {
        rows.reserve(arr->count());
        for (auto* child : CCArrayExt<CCNode*>(arr)) {
            rows.push_back(child);
        }
    }
    content->removeAllChildrenWithCleanup(false);
    for (auto& row : rows) {
        row->setPositionY(row->getPositionY() + totalH);
        scroll->m_contentLayer->addChild(row);
    }

    auto* sb = geode::Scrollbar::create(scroll);
    sb->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
    m_mainLayer->addChild(sb, 6);
    m_scrollbar = sb;

    if (hadPrevScroll) {
        float const minY = std::min(0.f, kListH - totalH);
        scroll->m_contentLayer->setPositionY(std::clamp(prevOffsetY, minY, 0.f));
    } else {
        scroll->scrollToTop();
    }
}

void ObsStudioPopup::buildControlTab(CCNode* content, float& y) {
    auto const& cfg = ObsManager::get().config();
    auto const& caps = platformCaps();
    auto tel = ObsManager::get().snapshotTelemetry();
    WeakRef<ObsStudioPopup> self = this;
    int idx = 0;

    // 1. Quick Actions Row
    {
        auto* row = makeStripeRow(content, y, 32.f, idx++);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto refreshAll = [self]() {
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) {
                    p->rebuildTabBody(true);
                    p->rebuildFooter();
                }
            });
        };

        auto* bRec = paimon::ui::makeButton(
            tel.recording ? "Stop REC" : tr("Grabar", "Record").c_str(),
            [refreshAll]() { ObsManager::get().toggleRecording(); refreshAll(); },
            tel.recording ? paimon::ui::Btn::Red : paimon::ui::Btn::Green, 68.f, 0.56f, "goldFont.fnt");
        auto* bPause = paimon::ui::makeButton(
            tel.paused ? "Resume" : "Pause",
            [refreshAll]() { ObsManager::get().togglePauseRecording(); refreshAll(); },
            tel.paused ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 58.f, 0.56f, "goldFont.fnt");
        setNativeButtonEnabled(bPause, tel.recording, tel.paused ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);

        auto* bStream = paimon::ui::makeButton(
            tel.streaming ? "Stop Live" : "Stream",
            [refreshAll]() { ObsManager::get().toggleStreaming(); refreshAll(); },
            tel.streaming ? paimon::ui::Btn::Red : paimon::ui::Btn::Cyan, 64.f, 0.56f, "goldFont.fnt");
        setNativeButtonEnabled(bStream, caps.supportsStreaming, tel.streaming ? paimon::ui::Btn::Red : paimon::ui::Btn::Cyan);

        auto* bReplay = paimon::ui::makeButton(
            tel.replayActive ? "Replay ON" : "Replay",
            [refreshAll]() {
                ObsManager::get().toggleReplayBuffer();
                ObsManager::get().saveConfig();
                refreshAll();
            },
            tel.replayActive ? paimon::ui::Btn::Blue : paimon::ui::Btn::Gray, 68.f, 0.56f, "goldFont.fnt");
        setNativeButtonEnabled(bReplay, caps.supportsReplayBuffer, tel.replayActive ? paimon::ui::Btn::Blue : paimon::ui::Btn::Gray);

        auto* bSnap = paimon::ui::makeButton(
            tr("Foto", "Snap").c_str(),
            []() { ObsManager::get().takeSnapshot(); },
            paimon::ui::Btn::Gray, 48.f, 0.56f, "goldFont.fnt");

        std::vector<CCMenuItem*> items = {bRec, bPause, bStream, bReplay, bSnap};
        for (auto* it : items) menu->addChild(it);
        paimon::ui::layoutButtonRow(items, 6.f, kListW - 6.f, 16.f, 5.f, paimon::ui::RowAlign::Center);
    }

    // 2. Quick Profiles
    addSectionRow(content, y, tr("Perfiles Rapidos OBS", "Quick OBS Presets"), idx);
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        struct PDef { ObsPreset p; char const* label; };
        static constexpr PDef kPresets[] = {
            {ObsPreset::Performance720p60, "720p60"},
            {ObsPreset::Showcase1080p60, "1080p60"},
            {ObsPreset::Showcase4K60, "4K60"},
            {ObsPreset::Stream936p60, "Stream"},
            {ObsPreset::ShortsVertical, "Shorts 9:16"},
        };
        std::vector<CCMenuItem*> items;
        for (auto const& pd : kPresets) {
            bool active = (cfg.video.preset == pd.p);
            ObsPreset preset = pd.p;
            auto* b = paimon::ui::makeButton(
                pd.label,
                [self, preset]() {
                    ObsManager::get().config().video.applyPreset(preset);
                    ObsManager::get().saveConfig();
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                },
                active ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray,
                68.f, 0.50f, "goldFont.fnt");
            menu->addChild(b);
            items.push_back(b);
        }
        paimon::ui::layoutButtonRow(items, 6.f, kListW - 6.f, 14.f, 4.f, paimon::ui::RowAlign::Center);
    }

    // 3. Audio Mixer with Live VU Meters + dB readout
    addSectionRow(content, y, tr("Mezclador de Audio OBS", "OBS Audio Mixer"), idx);

    auto addAudioRow = [&](
        char const* titleEs, char const* titleEn,
        AudioTrackKind kind, bool supported,
        CCLayerColor*& meterOut, CCLabelBMFont*& dbLblOut
    ) {
        auto const& track = resolveTrack(ObsManager::get().config().audio, kind);
        auto* row = makeStripeRow(content, y, 32.f, idx++);
        std::string subStr = !supported
            ? tr("No soportado en plataforma", "Unsupported on platform")
            : fmt::format("{}% {}", static_cast<int>(std::round(track.volume * 100.f)),
                          (!track.enabled || track.muted) ? "[OFF]" : "");
        addRowText(row, tr(titleEs, titleEn), subStr, 32.f, 122.f);

        auto* meterBg = CCLayerColor::create({15, 18, 25, 210}, 92.f, 7.f);
        meterBg->setPosition({132.f, 15.f});
        row->addChild(meterBg, 1);
        meterOut = CCLayerColor::create({70, 235, 110, 255}, 1.f, 7.f);
        meterOut->setPosition({132.f, 15.f});
        row->addChild(meterOut, 2);

        dbLblOut = CCLabelBMFont::create("-60 dB", "goldFont.fnt");
        dbLblOut->setScale(0.24f);
        dbLblOut->setAnchorPoint({0.f, 0.5f});
        dbLblOut->setPosition({132.f, 7.5f});
        row->addChild(dbLblOut, 2);

        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu, 3);

        bool const isOn = supported && track.enabled && !track.muted;
        auto* tog = paimon::ui::makeToggle(isOn, [self, kind, supported](bool on) {
            if (!supported) return;
            auto& t = resolveTrack(ObsManager::get().config().audio, kind);
            if (kind == AudioTrackKind::Game) {
                t.enabled = true;
                t.muted = !on;
            } else {
                t.enabled = on;
                t.muted = !on;
            }
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, 0.54f);
        tog->setEnabled(supported);
        tog->setPosition({kListW - 102.f, 16.f});
        menu->addChild(tog);

        auto* minusBtn = paimon::ui::makeButton("-", [self, kind]() {
            auto& t = resolveTrack(ObsManager::get().config().audio, kind);
            t.volume = std::max(0.f, t.volume - 0.1f);
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 24.f, 0.55f, "bigFont.fnt");
        setNativeButtonEnabled(minusBtn, supported, paimon::ui::Btn::Gray);
        minusBtn->setPosition({kListW - 64.f, 16.f});
        menu->addChild(minusBtn);

        auto* plusBtn = paimon::ui::makeButton("+", [self, kind]() {
            auto& t = resolveTrack(ObsManager::get().config().audio, kind);
            t.volume = std::min(2.0f, t.volume + 0.1f);
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 24.f, 0.55f, "bigFont.fnt");
        setNativeButtonEnabled(plusBtn, supported, paimon::ui::Btn::Gray);
        plusBtn->setPosition({kListW - 28.f, 16.f});
        menu->addChild(plusBtn);
    };

    addAudioRow("Juego (FMOD)", "Game (FMOD)", AudioTrackKind::Game, true, m_gameMeter, m_gameDbLbl);
    addAudioRow(
        fmt::format("Microfono ({})", caps.micBackendLabel).c_str(),
        fmt::format("Mic ({})", caps.micBackendLabel).c_str(),
        AudioTrackKind::Mic, caps.supportsMicCapture, m_micMeter, m_micDbLbl
    );
    addAudioRow("Sistema / Desktop", "Desktop Audio", AudioTrackKind::Desktop, caps.supportsDesktopAudio, m_deskMeter, m_deskDbLbl);

    // 4. Mic DSP & Device
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Gate Mic / Compresor / PTT", "Mic Gate / Comp / PTT"),
                   fmt::format("Gate {:.0f}dB | Comp {} | PTT {}",
                               cfg.audio.micNoiseGateDb,
                               cfg.audio.micCompressor ? "ON" : "OFF",
                               cfg.audio.micPushToTalk ? "ON" : "OFF"),
                   28.f, 195.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* gateBtn = paimon::ui::makeButton("Gate", [self]() {
            auto& a = ObsManager::get().config().audio;
            a.micNoiseGateDb += 4.f;
            if (a.micNoiseGateDb > -16.f) a.micNoiseGateDb = -60.f;
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 42.f, 0.48f, "goldFont.fnt");
        gateBtn->setPosition({kListW - 150.f, 14.f});
        menu->addChild(gateBtn);

        auto* compBtn = paimon::ui::makeButton("Comp", [self]() {
            auto& a = ObsManager::get().config().audio;
            a.micCompressor = !a.micCompressor;
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.audio.micCompressor ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 42.f, 0.48f, "goldFont.fnt");
        compBtn->setPosition({kListW - 104.f, 14.f});
        menu->addChild(compBtn);

        auto* pttBtn = paimon::ui::makeButton("PTT", [self]() {
            auto& a = ObsManager::get().config().audio;
            a.micPushToTalk = !a.micPushToTalk;
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.audio.micPushToTalk ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 38.f, 0.48f, "goldFont.fnt");
        pttBtn->setPosition({kListW - 60.f, 14.f});
        menu->addChild(pttBtn);

        auto* devBtn = paimon::ui::makeButton("Mic", [self]() {
            auto devs = ObsAudioEngine::enumerateInputDevices();
            if (devs.empty()) return;
            auto& a = ObsManager::get().config().audio;
            size_t nextIdx = 0;
            for (size_t i = 0; i < devs.size(); ++i) {
                if (devs[i].id == a.micDeviceId) { nextIdx = (i + 1) % devs.size(); break; }
            }
            a.micDeviceId = devs[nextIdx].id;
            a.mic.enabled = true;
            a.mic.muted = false;
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            PaimonNotify::show("Mic: " + devs[nextIdx].name, NotificationIcon::Info);
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Blue, 36.f, 0.48f, "goldFont.fnt");
        setNativeButtonEnabled(devBtn, caps.supportsMicCapture, paimon::ui::Btn::Blue);
        devBtn->setPosition({kListW - 20.f, 14.f});
        menu->addChild(devBtn);
    }

    // 5. Audio Sync Offset, Bitrate, Limiter & Multi-Track
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Sync Audio / Bitrate / Multipista", "Audio Sync / Bitrate / Multi-Track"),
                   fmt::format("{:+}ms | {}k | Lim {} | {}",
                               cfg.audio.audioOffsetMs, cfg.audio.audioBitrateKbps,
                               cfg.audio.gameLimiter ? "ON" : "OFF",
                               cfg.audio.multiTrackAudio ? "4-Track" : "Stereo"),
                   28.f, 200.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* offBtn = paimon::ui::makeButton(fmt::format("{}ms", cfg.audio.audioOffsetMs).c_str(), [self]() {
            auto& a = ObsManager::get().config().audio;
            a.audioOffsetMs += 25;
            if (a.audioOffsetMs > 250) a.audioOffsetMs = -250;
            ObsManager::get().notifyAudioConfigChanged();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 52.f, 0.46f, "goldFont.fnt");
        offBtn->setPosition({kListW - 140.f, 14.f});
        menu->addChild(offBtn);

        auto* brBtn = paimon::ui::makeButton(fmt::format("{}k", cfg.audio.audioBitrateKbps).c_str(), [self]() {
            static constexpr int kRates[] = {128, 192, 256, 320};
            auto& a = ObsManager::get().config().audio;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kRates); ++i) {
                if (a.audioBitrateKbps == kRates[i]) { next = (i + 1) % std::size(kRates); break; }
            }
            a.audioBitrateKbps = kRates[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 42.f, 0.46f, "goldFont.fnt");
        brBtn->setPosition({kListW - 86.f, 14.f});
        menu->addChild(brBtn);

        auto* mtBtn = paimon::ui::makeButton("4-Trk", [self]() {
            auto& a = ObsManager::get().config().audio;
            a.multiTrackAudio = !a.multiTrackAudio;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.audio.multiTrackAudio ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 48.f, 0.46f, "goldFont.fnt");
        setNativeButtonEnabled(mtBtn, caps.supportsMultiTrackAudio,
                               cfg.audio.multiTrackAudio ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
        mtBtn->setPosition({kListW - 32.f, 14.f});
        menu->addChild(mtBtn);
    }
}

void ObsStudioPopup::buildUiFilterTab(CCNode* content, float& y) {
    auto const& f = ObsManager::get().config().uiFilter;
    WeakRef<ObsStudioPopup> self = this;
    int idx = 0;

    // 1. Master Mode + Node Inspector Button
    {
        auto* row = makeStripeRow(content, y, 32.f, idx++);
        addRowText(row,
            tr("Solo ocultar en grabacion/stream", "Hide ONLY in recording/stream"),
            tr("Tu sigues viendo tu HUD mientras juegas", "You still see your HUD while playing"),
            32.f, 200.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        std::string inspLabel = f.customHiddenIds.empty()
            ? tr("Inspector", "Inspector")
            : fmt::format("Inspector ({})", f.customHiddenIds.size());
        auto* inspBtn = paimon::ui::makeButton(
            inspLabel.c_str(),
            [self]() {
                if (auto* p = ObsNodeInspectorPopup::create([self]() {
                    Loader::get()->queueInMainThread([self]() {
                        if (auto s = self.lock()) s->rebuildTabBody(true);
                    });
                })) {
                    p->show();
                }
            },
            paimon::ui::Btn::Cyan, 84.f, 0.50f, "goldFont.fnt");
        inspBtn->setPosition({kListW - 90.f, 16.f});
        menu->addChild(inspBtn);

        auto* tog = paimon::ui::makeToggle(f.onlyHideInOutput, [](bool on) {
            ObsManager::get().config().uiFilter.onlyHideInOutput = on;
            ObsManager::get().saveConfig();
        }, 0.60f);
        tog->setPosition({kListW - 24.f, 16.f});
        menu->addChild(tog);
    }

    // 2. Quick UI Exclusion Presets
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        struct UP { UiFilterPreset p; char const* es; char const* en; };
        static constexpr UP kUiPresets[] = {
            {UiFilterPreset::ShowAll, "Ver Todo", "Show All"},
            {UiFilterPreset::CleanShowcase, "Showcase", "Showcase"},
            {UiFilterPreset::StreamerHud, "Streamer", "Streamer"},
            {UiFilterPreset::NoModOverlays, "Sin Mods", "No Mods"},
            {UiFilterPreset::InvisiblePractice, "Practice", "Practice"},
        };
        std::vector<CCMenuItem*> items;
        for (auto const& up : kUiPresets) {
            UiFilterPreset preset = up.p;
            auto* b = paimon::ui::makeButton(
                tr(up.es, up.en).c_str(),
                [self, preset]() {
                    ObsManager::get().config().uiFilter.applyPreset(preset);
                    ObsManager::get().saveConfig();
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                },
                paimon::ui::Btn::Gray, 68.f, 0.48f, "goldFont.fnt");
            menu->addChild(b);
            items.push_back(b);
        }
        paimon::ui::layoutButtonRow(items, 6.f, kListW - 6.f, 14.f, 4.f, paimon::ui::RowAlign::Center);
    }

    auto addToggleRow = [&](char const* es, char const* en, char const* descEs, char const* descEn, bool ObsUiFilterConfig::*flagPtr) {
        auto* row = makeStripeRow(content, y, 26.f, idx++);
        addRowText(row, tr(es, en), tr(descEs, descEn), 26.f, 300.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        bool const val = ObsManager::get().config().uiFilter.*flagPtr;
        auto* tog = paimon::ui::makeToggle(val, [flagPtr](bool v) {
            ObsManager::get().config().uiFilter.*flagPtr = v;
            ObsManager::get().saveConfig();
        }, 0.56f);
        tog->setPosition({kListW - 24.f, 13.f});
        menu->addChild(tog);
    };

    addSectionRow(content, y, tr("HUD del Nivel (ON = Ocultar)", "Level HUD (ON = Hide)"), idx);
    addToggleRow("Barra de Progreso", "Progress Bar", "Ocultar barra superior de PlayLayer", "Hide PlayLayer progress bar", &ObsUiFilterConfig::hideProgressBar);
    addToggleRow("Porcentaje (%)", "Percentage Label", "Ocultar texto del porcentaje", "Hide percentage text", &ObsUiFilterConfig::hidePercentage);
    addToggleRow("Contador de Intentos", "Attempt Label", "Ocultar texto 'Attempt X'", "Hide 'Attempt X' text", &ObsUiFilterConfig::hideAttemptLabel);
    addToggleRow("Boton de Pausa", "Pause Button", "Ocultar boton pausa arriba derecha", "Hide top-right pause button", &ObsUiFilterConfig::hidePauseButton);
    addToggleRow("Info / Debug Label", "Level Info Label", "Ocultar texto debug de PlayLayer", "Hide PlayLayer debug info label", &ObsUiFilterConfig::hideInfoLabel);
    addToggleRow("UI Triggers del Nivel", "Level UI Triggers", "Ocultar capas UI Trigger del creador", "Hide creator UI Trigger layers", &ObsUiFilterConfig::hideUITriggerUI);

    addSectionRow(content, y, tr("Practice, Pausa y Controles", "Practice, Pause & Controls"), idx);
    addToggleRow("Botones de Practice", "Practice UI Buttons", "Ocultar botones de checkpoint", "Hide checkpoint +/- UI", &ObsUiFilterConfig::hidePracticeButtons);
    addToggleRow("Gemas de Checkpoint", "Checkpoint Gems", "Ocultar gemas fisicas en el nivel", "Hide physical checkpoint gems", &ObsUiFilterConfig::hidePracticeCheckpoints);
    addToggleRow("Controles Platformer", "Platformer Controls", "Ocultar D-Pad / botones tactiles", "Hide D-Pad / touch buttons", &ObsUiFilterConfig::hidePlatformerControls);
    addToggleRow("Menu de Pausa", "Pause Menu Layer", "Ocultar PauseLayer y popups", "Hide PauseLayer & popups", &ObsUiFilterConfig::hidePauseMenu);

    addSectionRow(content, y, tr("Mods, Jugadores y Efectos", "Mods, Players & FX"), idx);
    addToggleRow("Hitboxes y Debug Draw", "Hitboxes / Debug Draw", "Ocultar hitboxes GD, Eclipse, MH", "Hide GD/Eclipse/MH hitboxes", &ObsUiFilterConfig::hideHitboxesDebug);
    addToggleRow("Overlays de Otros Mods", "Third-Party Mod Overlays", "MH, Eclipse, GDH, QoL, RunInfo, XDBot", "MH, Eclipse, GDH, QoL, RunInfo, XDBot", &ObsUiFilterConfig::hideModOverlays);
    addToggleRow("Jugadores Globed", "Globed Players", "Ocultar jugadores y nombres Globed", "Hide Globed players & nametags", &ObsUiFilterConfig::hideGlobedPlayers);
    addToggleRow("Overlays de Paimbnails", "Paimbnails Overlays", "StatusDock, Pet, Toasts, HUD OBS", "StatusDock, Pet, Toasts, OBS HUD", &ObsUiFilterConfig::hidePaimonOverlays);
    addToggleRow("Cursor Personalizado", "Custom Cursor", "No incluir el cursor en la grabacion", "Exclude custom cursor from capture", &ObsUiFilterConfig::hideCustomCursor);
    addToggleRow("Jugador 1 (P1)", "Player 1", "Ocultar icono P1 (modo showcase)", "Hide Player 1 icon", &ObsUiFilterConfig::hidePlayer1);
    addToggleRow("Jugador 2 (P2)", "Player 2", "Ocultar icono P2 (modo dual)", "Hide Player 2 icon", &ObsUiFilterConfig::hidePlayer2);
    addToggleRow("Particulas y Efectos", "Particles & Death FX", "Ocultar explosiones y particulas", "Hide death explosions & particles", &ObsUiFilterConfig::hideParticlesAndEffects);
}

void ObsStudioPopup::buildScenesTab(CCNode* content, float& y) {
    auto const& cfg = ObsManager::get().config();
    auto const& caps = platformCaps();
    WeakRef<ObsStudioPopup> self = this;
    int idx = 0;

    // 1. Scene Selector + Add/Duplicate/Delete
    addSectionRow(content, y, tr("Escenas OBS", "OBS Scenes"), idx);
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        std::vector<CCMenuItem*> items;
        size_t maxInline = std::min<size_t>(cfg.scenes.scenes.size(), 4);
        for (size_t i = 0; i < maxInline; ++i) {
            auto const& sc = cfg.scenes.scenes[i];
            bool active = (sc.id == cfg.scenes.activeSceneId);
            std::string id = sc.id;
            auto* b = paimon::ui::makeButton(
                sc.name.c_str(),
                [self, id]() {
                    ObsManager::get().switchScene(id);
                    ObsManager::get().saveConfig();
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                },
                active ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray,
                84.f, 0.48f, "goldFont.fnt");
            menu->addChild(b);
            items.push_back(b);
        }
        paimon::ui::layoutButtonRow(items, 6.f, kListW - 6.f, 14.f, 4.f, paimon::ui::RowAlign::Center);
    }

    // Scene management row (Next/Add/Dup/Del)
    {
        auto* row = makeStripeRow(content, y, 26.f, idx++);
        auto const* activeSc = cfg.scenes.findScene(cfg.scenes.activeSceneId);
        addRowText(row,
            fmt::format("{}: {}", tr("Activa", "Active"), activeSc ? activeSc->name : "-"),
            fmt::format("{} {}", cfg.scenes.scenes.size(), tr("escenas", "scenes")),
            26.f, 170.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* nextBtn = paimon::ui::makeButton("Next", [self]() {
            auto& sc = ObsManager::get().config().scenes;
            if (sc.scenes.size() < 2) return;
            for (size_t i = 0; i < sc.scenes.size(); ++i) {
                if (sc.scenes[i].id == sc.activeSceneId) {
                    ObsManager::get().switchScene(sc.scenes[(i + 1) % sc.scenes.size()].id);
                    ObsManager::get().saveConfig();
                    break;
                }
            }
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 44.f, 0.46f, "goldFont.fnt");
        nextBtn->setPosition({kListW - 178.f, 13.f});
        menu->addChild(nextBtn);

        auto* addBtn = paimon::ui::makeButton("+ Esc", [self]() {
            auto& sc = ObsManager::get().config().scenes;
            std::string newId = sc.addScene("");
            ObsManager::get().switchScene(newId);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Green, 48.f, 0.46f, "goldFont.fnt");
        addBtn->setPosition({kListW - 128.f, 13.f});
        menu->addChild(addBtn);

        auto* dupBtn = paimon::ui::makeButton("Dup", [self]() {
            auto& sc = ObsManager::get().config().scenes;
            sc.duplicateScene(sc.activeSceneId);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Blue, 42.f, 0.46f, "goldFont.fnt");
        dupBtn->setPosition({kListW - 78.f, 13.f});
        menu->addChild(dupBtn);

        auto* delBtn = paimon::ui::makeButton("Del", [self]() {
            auto& sc = ObsManager::get().config().scenes;
            if (sc.removeScene(sc.activeSceneId)) {
                ObsManager::get().saveConfig();
                Loader::get()->queueInMainThread([self]() {
                    if (auto p = self.lock()) p->rebuildTabBody(true);
                });
            }
        }, paimon::ui::Btn::Red, 38.f, 0.46f, "goldFont.fnt");
        setNativeButtonEnabled(delBtn, cfg.scenes.scenes.size() > 1, paimon::ui::Btn::Red);
        delBtn->setPosition({kListW - 32.f, 13.f});
        menu->addChild(delBtn);
    }

    // 2. Auto Scene Switcher & Transition
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        char const* transName = cfg.scenes.transition == ObsTransitionType::Cut ? "Cut"
                              : (cfg.scenes.transition == ObsTransitionType::Fade ? "Fade"
                              : (cfg.scenes.transition == ObsTransitionType::SlideLeft ? "Slide" : "Zoom"));
        addRowText(row,
            tr("Cambio Automatico de Escena", "Auto Scene Switcher"),
            fmt::format("{}: {} ({}ms)", tr("Transicion", "Transition"), transName, cfg.scenes.transitionMs),
            28.f, 180.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* durBtn = paimon::ui::makeButton(fmt::format("{}ms", cfg.scenes.transitionMs).c_str(), [self]() {
            static constexpr int kMs[] = {150, 250, 400, 600};
            auto& sc = ObsManager::get().config().scenes;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kMs); ++i) {
                if (sc.transitionMs == kMs[i]) { next = (i + 1) % std::size(kMs); break; }
            }
            sc.transitionMs = kMs[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 48.f, 0.46f, "goldFont.fnt");
        durBtn->setPosition({kListW - 128.f, 14.f});
        menu->addChild(durBtn);

        auto* transBtn = paimon::ui::makeButton(transName, [self]() {
            auto& sc = ObsManager::get().config().scenes;
            sc.transition = static_cast<ObsTransitionType>((static_cast<int>(sc.transition) + 1) % 4);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 52.f, 0.48f, "goldFont.fnt");
        transBtn->setPosition({kListW - 74.f, 14.f});
        menu->addChild(transBtn);

        auto* tog = paimon::ui::makeToggle(cfg.scenes.autoSwitchScenes, [](bool v) {
            ObsManager::get().config().scenes.autoSwitchScenes = v;
            ObsManager::get().saveConfig();
        }, 0.58f);
        tog->setPosition({kListW - 24.f, 14.f});
        menu->addChild(tog);
    }

    // 3. Add Sources Row
    addSectionRow(content, y, tr("Agregar Fuentes a la Escena Activa", "Add Sources to Active Scene"), idx);
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto addSourceAndRefresh = [self](ObsSource src) {
            auto& scCfg = ObsManager::get().config().scenes;
            if (auto* sc = scCfg.findScene(scCfg.activeSceneId)) {
                int nextId = static_cast<int>(sc->sources.size()) + 1;
                src.id = fmt::format("src_{}_{}", sc->id, nextId);
                src.zOrder = static_cast<int>(sc->sources.size()) * 5 + 5;
                sc->sources.push_back(std::move(src));
                ObsManager::get().saveConfig();
            }
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        };

        auto* bImg = paimon::ui::makeButton("+ Img", [addSourceAndRefresh]() {
            pt::pickImage([addSourceAndRefresh](auto res) {
                if (!res || !res.unwrap().has_value()) return;
                ObsSource s;
                s.name = res.unwrap()->filename().string();
                s.type = ObsSourceType::ImageOverlay;
                s.assetPath = paimon::paths::toUtf8(*res.unwrap());
                s.x = 0.03f; s.y = 0.04f; s.width = 0.18f; s.height = 0.24f;
                addSourceAndRefresh(std::move(s));
            });
        }, paimon::ui::Btn::Green, 50.f, 0.48f, "goldFont.fnt");

        auto* bCam = paimon::ui::makeButton("+ Cam", [addSourceAndRefresh]() {
            ObsSource s;
            s.name = "Webcam";
            s.type = ObsSourceType::Webcam;
            s.x = 0.76f; s.y = 0.70f; s.width = 0.21f; s.height = 0.26f;
            s.circleMask = true;
            addSourceAndRefresh(std::move(s));
        }, paimon::ui::Btn::Cyan, 50.f, 0.48f, "goldFont.fnt");
        setNativeButtonEnabled(bCam, caps.supportsWebcam, paimon::ui::Btn::Cyan);

        auto* bTxt = paimon::ui::makeButton(tr("+ Texto", "+ Text").c_str(), [addSourceAndRefresh]() {
            ObsSource s;
            s.name = "Stats HUD";
            s.type = ObsSourceType::TextHud;
            s.x = 0.02f; s.y = 0.90f; s.width = 0.42f; s.height = 0.07f;
            s.textTemplate = "{level} | {percent}% | Att {attempt} | {cps} CPS";
            addSourceAndRefresh(std::move(s));
        }, paimon::ui::Btn::Blue, 56.f, 0.48f, "goldFont.fnt");

        auto* bInp = paimon::ui::makeButton("+ Inputs", [addSourceAndRefresh]() {
            ObsSource s;
            s.name = "Input Display";
            s.type = ObsSourceType::InputDisplay;
            s.x = 0.02f; s.y = 0.04f; s.width = 0.16f; s.height = 0.08f;
            addSourceAndRefresh(std::move(s));
        }, paimon::ui::Btn::Gray, 56.f, 0.48f, "goldFont.fnt");

        auto* bVis = paimon::ui::makeButton("+ Audio", [addSourceAndRefresh]() {
            ObsSource s;
            s.name = "Audio Spectrum";
            s.type = ObsSourceType::AudioVisualizer;
            s.x = 0.72f; s.y = 0.03f; s.width = 0.25f; s.height = 0.10f;
            addSourceAndRefresh(std::move(s));
        }, paimon::ui::Btn::Gray, 56.f, 0.48f, "goldFont.fnt");

        auto* bCol = paimon::ui::makeButton("+ Color", [addSourceAndRefresh]() {
            ObsSource s;
            s.name = "Banner";
            s.type = ObsSourceType::ColorBackdrop;
            s.x = 0.0f; s.y = 0.88f; s.width = 1.0f; s.height = 0.12f;
            s.colorRgba = 0x10141EC8;
            addSourceAndRefresh(std::move(s));
        }, paimon::ui::Btn::Gray, 56.f, 0.48f, "goldFont.fnt");

        std::vector<CCMenuItem*> items = {bImg, bCam, bTxt, bInp, bVis, bCol};
        for (auto* it : items) menu->addChild(it);
        paimon::ui::layoutButtonRow(items, 4.f, kListW - 4.f, 14.f, 3.f, paimon::ui::RowAlign::Center);
    }

    // 4. Sources List (all callbacks capture sceneId + index safely by value)
    std::string activeSceneId = cfg.scenes.activeSceneId;
    if (auto const* sc = cfg.scenes.findScene(activeSceneId)) {
        for (size_t i = 0; i < sc->sources.size(); ++i) {
            auto const& src = sc->sources[i];
            auto* row = makeStripeRow(content, y, 28.f, idx++);
            addRowText(row, src.name,
                       fmt::format("Z{} Pos({:.0f},{:.0f}) Size({:.0f}x{:.0f}%)",
                                   src.zOrder, src.x * 100.f, src.y * 100.f, src.width * 100.f, src.height * 100.f),
                       28.f, 148.f);
            auto* menu = ObsClippedMenu::create(m_scroll);
            menu->setPosition({0.f, 0.f});
            row->addChild(menu);

            auto* visTog = paimon::ui::makeToggle(src.visible, [activeSceneId, i](bool v) {
                if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                    if (i < s->sources.size()) {
                        s->sources[i].visible = v;
                        ObsManager::get().saveConfig();
                    }
                }
            }, 0.50f);
            visTog->setPosition({kListW - 210.f, 14.f});
            menu->addChild(visTog);

            if (src.type != ObsSourceType::GameCapture) {
                auto* sizeBtn = paimon::ui::makeButton("Size", [self, activeSceneId, i]() {
                    if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                        if (i < s->sources.size()) {
                            auto& item = s->sources[i];
                            if (item.width < 0.20f) { item.width = 0.28f; item.height = 0.28f; }
                            else if (item.width < 0.35f) { item.width = 0.42f; item.height = 0.40f; }
                            else { item.width = 0.16f; item.height = 0.16f; }
                            ObsManager::get().saveConfig();
                        }
                    }
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                }, paimon::ui::Btn::Gray, 34.f, 0.44f, "goldFont.fnt");
                sizeBtn->setPosition({kListW - 172.f, 14.f});
                menu->addChild(sizeBtn);

                auto* cornerBtn = paimon::ui::makeButton("Pos", [self, activeSceneId, i]() {
                    if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                        if (i < s->sources.size()) {
                            auto& item = s->sources[i];
                            if (item.x < 0.4f && item.y < 0.4f) { item.x = 0.74f; item.y = 0.04f; }
                            else if (item.x >= 0.4f && item.y < 0.4f) { item.x = 0.74f; item.y = 0.70f; }
                            else if (item.x >= 0.4f && item.y >= 0.4f) { item.x = 0.03f; item.y = 0.70f; }
                            else { item.x = 0.03f; item.y = 0.04f; }
                            ObsManager::get().saveConfig();
                        }
                    }
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                }, paimon::ui::Btn::Gray, 32.f, 0.44f, "goldFont.fnt");
                cornerBtn->setPosition({kListW - 135.f, 14.f});
                menu->addChild(cornerBtn);

                auto* zBtn = paimon::ui::makeButton("Z+", [self, activeSceneId, i]() {
                    if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                        if (i < s->sources.size()) {
                            s->sources[i].zOrder = (s->sources[i].zOrder + 5) % 50;
                            ObsManager::get().saveConfig();
                        }
                    }
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                }, paimon::ui::Btn::Gray, 28.f, 0.44f, "goldFont.fnt");
                zBtn->setPosition({kListW - 101.f, 14.f});
                menu->addChild(zBtn);

                char const* fxLabel = (src.type == ObsSourceType::TextHud)
                    ? "Tpl"
                    : (src.circleMask ? "Circ" : (src.chromaKey ? "Key" : "FX"));
                auto* fxBtn = paimon::ui::makeButton(fxLabel, [self, activeSceneId, i]() {
                    if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                        if (i < s->sources.size()) {
                            auto& item = s->sources[i];
                            if (item.type == ObsSourceType::TextHud) {
                                static char const* kTpls[] = {
                                    "{level} | {percent}% (Best {best}%) | Att {attempt} | {cps} CPS",
                                    "{percent}% | {cps} CPS | {fps} FPS",
                                    "{level} - Att {attempt} | Clicks {clicks}",
                                };
                                size_t next = 0;
                                for (size_t k = 0; k < std::size(kTpls); ++k) {
                                    if (item.textTemplate == kTpls[k]) { next = (k + 1) % std::size(kTpls); break; }
                                }
                                item.textTemplate = kTpls[next];
                            } else {
                                if (!item.circleMask && !item.chromaKey) { item.circleMask = true; }
                                else if (item.circleMask) { item.circleMask = false; item.chromaKey = true; }
                                else { item.chromaKey = false; }
                            }
                            ObsManager::get().saveConfig();
                        }
                    }
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                }, (src.circleMask || src.chromaKey) ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray,
                   34.f, 0.44f, "goldFont.fnt");
                fxBtn->setPosition({kListW - 64.f, 14.f});
                menu->addChild(fxBtn);

                auto* delBtn = paimon::ui::makeButton("X", [self, activeSceneId, i]() {
                    if (auto* s = ObsManager::get().config().scenes.findScene(activeSceneId)) {
                        if (i < s->sources.size()) {
                            s->sources.erase(s->sources.begin() + static_cast<ptrdiff_t>(i));
                            ObsManager::get().saveConfig();
                        }
                    }
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p = self.lock()) p->rebuildTabBody(true);
                    });
                }, paimon::ui::Btn::Red, 24.f, 0.48f, "bigFont.fnt");
                delBtn->setPosition({kListW - 22.f, 14.f});
                menu->addChild(delBtn);
            }
        }
    }

    // 5. GPU Post-FX & Aspect Controls
    addSectionRow(content, y, tr("Post-FX GPU y Frame Blend", "GPU Post-FX & Frame Blend"), idx);
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Frame Blend / Aspect / Reset", "Frame Blend / Aspect / Reset"),
                   fmt::format("Blend {:.0f}% | Aspect {}",
                               cfg.video.frameBlendAmount * 100.f,
                               cfg.video.keepAspectRatio ? "Fit" : "Stretch"),
                   28.f, 185.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* blendBtn = paimon::ui::makeButton(fmt::format("{:.0f}%", cfg.video.frameBlendAmount * 100.f).c_str(), [self]() {
            static constexpr float kBlends[] = {0.0f, 0.35f, 0.55f, 0.75f};
            auto& v = ObsManager::get().config().video;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kBlends); ++i) {
                if (std::abs(v.frameBlendAmount - kBlends[i]) < 0.05f) { next = (i + 1) % std::size(kBlends); break; }
            }
            v.frameBlendAmount = kBlends[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.video.frameBlendAmount > 0.01f ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 46.f, 0.46f, "goldFont.fnt");
        blendBtn->setPosition({kListW - 144.f, 14.f});
        menu->addChild(blendBtn);

        auto* aspBtn = paimon::ui::makeButton(cfg.video.keepAspectRatio ? "Fit" : "Fill", [self]() {
            auto& v = ObsManager::get().config().video;
            v.keepAspectRatio = !v.keepAspectRatio;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.video.keepAspectRatio ? paimon::ui::Btn::Blue : paimon::ui::Btn::Gray, 42.f, 0.46f, "goldFont.fnt");
        aspBtn->setPosition({kListW - 94.f, 14.f});
        menu->addChild(aspBtn);

        auto* rstBtn = paimon::ui::makeButton("Reset", [self]() {
            ObsManager::get().config().video.resetPostFx();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Red, 50.f, 0.46f, "goldFont.fnt");
        rstBtn->setPosition({kListW - 36.f, 14.f});
        menu->addChild(rstBtn);
    }
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Color y Nitidez GPU", "GPU Color & Sharpen"),
                   fmt::format("Bri {:+.1f} | Con {:.1f} | Sat {:.1f} | Shp {:.1f}",
                               cfg.video.brightness, cfg.video.contrast, cfg.video.saturation, cfg.video.sharpen),
                   28.f, 185.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* conBtn = paimon::ui::makeButton("Con", [self]() {
            auto& v = ObsManager::get().config().video;
            v.contrast += 0.1f;
            if (v.contrast > 1.35f) v.contrast = 0.8f;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 40.f, 0.46f, "goldFont.fnt");
        conBtn->setPosition({kListW - 144.f, 14.f});
        menu->addChild(conBtn);

        auto* satBtn = paimon::ui::makeButton("Sat", [self]() {
            auto& v = ObsManager::get().config().video;
            v.saturation += 0.15f;
            if (v.saturation > 1.6f) v.saturation = 0.7f;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 40.f, 0.46f, "goldFont.fnt");
        satBtn->setPosition({kListW - 96.f, 14.f});
        menu->addChild(satBtn);

        auto* shpBtn = paimon::ui::makeButton("Sharp", [self]() {
            auto& v = ObsManager::get().config().video;
            v.sharpen += 0.25f;
            if (v.sharpen > 1.01f) v.sharpen = 0.0f;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.video.sharpen > 0.05f ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 48.f, 0.46f, "goldFont.fnt");
        shpBtn->setPosition({kListW - 42.f, 14.f});
        menu->addChild(shpBtn);
    }
}

void ObsStudioPopup::buildClipsTab(CCNode* content, float& y) {
    auto const& c = ObsManager::get().config().clips;
    auto const& caps = platformCaps();
    WeakRef<ObsStudioPopup> self = this;
    int idx = 0;

    // 1. Replay Buffer Master
    {
        auto* row = makeStripeRow(content, y, 30.f, idx++);
        addRowText(row,
            tr("Replay Buffer en RAM (Clips)", "In-RAM Replay Buffer"),
            caps.supportsReplayBuffer
                ? fmt::format("{}s | +{:.0f}s | {}MB RAM", c.replaySeconds, c.postEventSeconds, c.maxClipRamMB)
                : tr("No soportado en esta plataforma", "Unsupported on this platform"),
            30.f, 200.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* ramBtn = paimon::ui::makeButton(fmt::format("{}MB", c.maxClipRamMB).c_str(), [self]() {
            static constexpr int kRams[] = {64, 128, 192, 256, 384, 512};
            auto& cl = ObsManager::get().config().clips;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kRams); ++i) {
                if (cl.maxClipRamMB == kRams[i]) { next = (i + 1) % std::size(kRams); break; }
            }
            cl.maxClipRamMB = kRams[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 46.f, 0.46f, "goldFont.fnt");
        ramBtn->setPosition({kListW - 122.f, 15.f});
        menu->addChild(ramBtn);

        auto* durBtn = paimon::ui::makeButton(fmt::format("{}s", c.replaySeconds).c_str(), [self]() {
            static constexpr int kDurs[] = {15, 30, 45, 60, 90, 120, 180};
            auto& cl = ObsManager::get().config().clips;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kDurs); ++i) {
                if (cl.replaySeconds == kDurs[i]) { next = (i + 1) % std::size(kDurs); break; }
            }
            cl.replaySeconds = kDurs[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 42.f, 0.48f, "goldFont.fnt");
        durBtn->setPosition({kListW - 72.f, 15.f});
        menu->addChild(durBtn);

        auto* tog = paimon::ui::makeToggle(ObsManager::get().snapshotTelemetry().replayActive, [self](bool on) {
            if (on) ObsManager::get().startReplayBuffer();
            else ObsManager::get().stopReplayBuffer();
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) {
                    p->rebuildTabBody(true);
                    p->rebuildFooter();
                }
            });
        }, 0.58f);
        tog->setEnabled(caps.supportsReplayBuffer);
        tog->setPosition({kListW - 24.f, 15.f});
        menu->addChild(tog);
    }

    // 2. Smart Triggers (capture member pointers, never raw references!)
    addSectionRow(content, y, tr("Disparadores Inteligentes", "Smart Auto-Clip Triggers"), idx);

    auto addTriggerRow = [&](char const* es, char const* en, bool ObsSmartClipsConfig::*flagPtr,
                             char const* stepBtnLabel, std::function<void()> onStep) {
        auto* row = makeStripeRow(content, y, 26.f, idx++);
        addRowText(row, tr(es, en), "", 26.f, 230.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        if (stepBtnLabel && onStep) {
            auto* stepB = paimon::ui::makeButton(stepBtnLabel, [self, onStep]() {
                onStep();
                ObsManager::get().saveConfig();
                Loader::get()->queueInMainThread([self]() {
                    if (auto p = self.lock()) p->rebuildTabBody(true);
                });
            }, paimon::ui::Btn::Gray, 52.f, 0.48f, "goldFont.fnt");
            stepB->setPosition({kListW - 78.f, 13.f});
            menu->addChild(stepB);
        }

        bool const val = ObsManager::get().config().clips.*flagPtr;
        auto* tog = paimon::ui::makeToggle(val, [flagPtr](bool v) {
            ObsManager::get().config().clips.*flagPtr = v;
            ObsManager::get().saveConfig();
        }, 0.55f);
        tog->setPosition({kListW - 24.f, 13.f});
        menu->addChild(tog);
    };

    addTriggerRow("Nuevo Record (New Best)", "New Best", &ObsSmartClipsConfig::clipOnNewBest,
                  fmt::format(">={}%", c.newBestMinPercent).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.newBestMinPercent = (cl.newBestMinPercent >= 90) ? 10 : cl.newBestMinPercent + 15;
    });

    addTriggerRow("Nivel Completado (GG 100%)", "Level Complete (GG)", &ObsSmartClipsConfig::clipOnLevelComplete, nullptr, nullptr);

    addTriggerRow("Muerte en % Alto (Pain Clip)", "High-% Death Clip", &ObsSmartClipsConfig::clipOnHighPercentDeath,
                  fmt::format(">={}%", c.highDeathMinPercent).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.highDeathMinPercent = (cl.highDeathMinPercent >= 95) ? 50 : cl.highDeathMinPercent + 5;
    });

    addTriggerRow("Moneda Recogida (Coin)", "Coin Collected", &ObsSmartClipsConfig::clipOnCoinCollected, nullptr, nullptr);

    addTriggerRow("Pico de Microfono (Reaccion)", "Mic Reaction Spike", &ObsSmartClipsConfig::clipOnMicSpike,
                  fmt::format("{:.0f}dB", c.micSpikeDb).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.micSpikeDb = (cl.micSpikeDb >= -4.f) ? -24.f : cl.micSpikeDb + 4.f;
    });

    addTriggerRow("Rafaga de Clicks (High CPS)", "High CPS Burst", &ObsSmartClipsConfig::clipOnHighCps,
                  fmt::format("{:.0f}CPS", c.highCpsThreshold).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.highCpsThreshold = (cl.highCpsThreshold >= 20.f) ? 8.f : cl.highCpsThreshold + 2.f;
    });

    addTriggerRow("Clips en Modo Practice", "Clips in Practice Mode", &ObsSmartClipsConfig::clipInPracticeMode, nullptr, nullptr);
    addTriggerRow("Guardar Miniatura (.png)", "Save Clip Thumbnail (.png)", &ObsSmartClipsConfig::saveClipThumbnail,
                  fmt::format("{:.0f}s CD", c.cooldownSeconds).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.cooldownSeconds += 3.f;
        if (cl.cooldownSeconds > 15.f) cl.cooldownSeconds = 3.f;
    });

    // 3. Verification Auto-Record
    addSectionRow(content, y, tr("Modo Verificacion / Auto-Record", "Verification Auto-Record Mode"), idx);
    addTriggerRow("Auto-Grabar al Entrar al Nivel", "Auto-Record on Level Start", &ObsSmartClipsConfig::autoRecordOnLevelStart, nullptr, nullptr);
    addTriggerRow("Descartar Runs Bajas al Salir", "Auto-Discard Low-% Runs", &ObsSmartClipsConfig::autoDiscardLowPercent,
                  fmt::format("<{}%", c.autoDiscardThresholdPct).c_str(), []() {
        auto& cl = ObsManager::get().config().clips;
        cl.autoDiscardThresholdPct = (cl.autoDiscardThresholdPct >= 80) ? 10 : cl.autoDiscardThresholdPct + 10;
    });
    addTriggerRow("Marcadores de Capitulo (.txt)", "Auto Chapter Markers", &ObsSmartClipsConfig::autoChapterMarkers, nullptr, nullptr);

    // 4. Saved Clips Gallery
    auto clips = ObsManager::get().loadClips();
    uint64_t const totalBytes = ObsSmartClips::totalClipsBytes(clips);
    {
        auto* row = makeStripeRow(content, y, 22.f, idx++);
        auto* lbl = CCLabelBMFont::create(
            fmt::format("{} ({} | {:.1f} MB)", tr("Galeria de Clips", "Saved Clips"), clips.size(), totalBytes / 1048576.0).c_str(),
            "goldFont.fnt");
        lbl->setScale(0.35f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({8.f, 11.f});
        row->addChild(lbl);

        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* folderB = paimon::ui::makeButton(tr("Carpeta", "Folder").c_str(), []() {
            auto dir = ObsManager::get().config().clips.clipsDir.empty()
                ? ObsConfig::defaultClipsDir()
                : paimon::paths::fromUtf8(ObsManager::get().config().clips.clipsDir);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            geode::utils::file::openFolder(paimon::paths::toSdkPath(dir));
        }, paimon::ui::Btn::Gray, 52.f, 0.42f, "goldFont.fnt");
        folderB->setPosition({kListW - 86.f, 11.f});
        menu->addChild(folderB);

        auto* clearB = paimon::ui::makeButton(tr("Vaciar", "Clear").c_str(), [self]() {
            auto dir = ObsManager::get().config().clips.clipsDir.empty()
                ? ObsConfig::defaultClipsDir()
                : paimon::paths::fromUtf8(ObsManager::get().config().clips.clipsDir);
            ObsSmartClips::deleteAllClips(dir);
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Red, 48.f, 0.42f, "goldFont.fnt");
        setNativeButtonEnabled(clearB, !clips.empty(), paimon::ui::Btn::Red);
        clearB->setPosition({kListW - 30.f, 11.f});
        menu->addChild(clearB);
    }

    if (clips.empty()) {
        auto* row = makeStripeRow(content, y, 26.f, idx++);
        addRowText(row, tr("Aun no hay clips guardados", "No saved clips yet"),
                   tr("Activa Replay Buffer y pulsa Clip o juega un nivel", "Enable Replay Buffer and press Clip or play"),
                   26.f, 340.f);
    } else {
        for (size_t i = 0; i < std::min<size_t>(clips.size(), 30); ++i) {
            auto const& clip = clips[i];
            auto* row = makeStripeRow(content, y, 28.f, idx++);
            addRowText(row,
                fmt::format("{} ({}% - {})", clip.levelName, clip.percent, clip.triggerReason),
                fmt::format("{:.1f}s | {:.1f} MB", clip.durationSec, clip.fileSizeBytes / 1048576.0),
                28.f, 250.f);
            auto* menu = ObsClippedMenu::create(m_scroll);
            menu->setPosition({0.f, 0.f});
            row->addChild(menu);

            auto* openBtn = paimon::ui::makeButton(tr("Abrir", "Open").c_str(), [clip]() {
                geode::utils::file::openFolder(paimon::paths::toSdkPath(paimon::paths::fromUtf8(clip.filePath)));
            }, paimon::ui::Btn::Cyan, 52.f, 0.48f, "goldFont.fnt");
            openBtn->setPosition({kListW - 64.f, 14.f});
            menu->addChild(openBtn);

            auto* delBtn = paimon::ui::makeButton("X", [self, clip]() {
                ObsSmartClips::deleteClip(clip);
                Loader::get()->queueInMainThread([self]() {
                    if (auto p = self.lock()) p->rebuildTabBody(true);
                });
            }, paimon::ui::Btn::Red, 26.f, 0.50f, "bigFont.fnt");
            delBtn->setPosition({kListW - 22.f, 14.f});
            menu->addChild(delBtn);
        }
    }
}

void ObsStudioPopup::buildOutputTab(CCNode* content, float& y) {
    auto const& cfg = ObsManager::get().config();
    auto const& caps = platformCaps();
    WeakRef<ObsStudioPopup> self = this;
    int idx = 0;

    // 1. Platform Engine Status
    auto probe = ObsEncoderSession::probeEncoders(false);
    {
        auto* row = makeStripeRow(content, y, 30.f, idx++);
        std::string titleTxt;
        std::string subTxt;
        if (caps.supportsFfmpeg) {
            titleTxt = probe.ffmpegAvailable
                ? fmt::format("FFmpeg OK ({})", encoderDisplayName(probe.bestDetected))
                : fmt::format("{} ({})", tr("Motor nativo", "Native engine"), caps.nativeEncoderLabel);
            subTxt = probe.ffmpegAvailable
                ? tr("Streaming RTMP/SRT, GPU Encoders y MKV listos", "RTMP/SRT Streaming, GPU Encoders & MKV ready")
                : tr("Instala FFmpeg en 1 clic para Stream y NVENC/x264", "Install FFmpeg in 1 click for Stream & NVENC/x264");
        } else {
            titleTxt = fmt::format("{} ({})", caps.platformName, caps.nativeEncoderLabel);
            subTxt = caps.supportsStreaming
                ? tr("Grabacion + Streaming RTMP/RTMPS nativo", "Native recording + RTMP/RTMPS streaming")
                : tr("Grabacion hardware nativa sin dependencias externas", "Zero-dependency native hardware recording");
        }

        addRowText(row, titleTxt, subTxt, 30.f, 270.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        if (caps.supportsFfmpeg) {
            auto* ffBtn = paimon::ui::makeButton(
                probe.ffmpegAvailable ? "Re-scan" : tr("Instalar", "Install").c_str(),
                [self, probe]() {
                    if (probe.ffmpegAvailable) {
                        ObsEncoderSession::probeEncoders(true);
                        Loader::get()->queueInMainThread([self]() {
                            if (auto p = self.lock()) p->rebuildTabBody(true);
                        });
                        return;
                    }
                    PaimonNotify::show(tr("Descargando FFmpeg...", "Downloading FFmpeg..."), NotificationIcon::Info);
                    paimon::menumusic::FfmpegBootstrap::get().ensureInstalled(
                        nullptr,
                        [self](bool ok, std::string msg) {
                            if (ok) {
                                ObsEncoderSession::probeEncoders(true);
                                PaimonNotify::show(tr("FFmpeg listo para OBS!", "FFmpeg ready for OBS!"), NotificationIcon::Success);
                            } else {
                                PaimonNotify::show("FFmpeg error: " + msg, NotificationIcon::Error);
                            }
                            if (auto p = self.lock()) p->rebuildTabBody(true);
                        });
                },
                probe.ffmpegAvailable ? paimon::ui::Btn::Gray : paimon::ui::Btn::Green,
                78.f, 0.50f, "goldFont.fnt");
            ffBtn->setPosition({kListW - 46.f, 15.f});
            menu->addChild(ffBtn);
        }
    }

    // 2. Video Encoder, Resolution, FPS, Quality Preset
    addSectionRow(content, y, tr("Codificador y Video", "Video & Encoder"), idx);
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        char const* qualName = cfg.video.qualityPreset == EncoderQualityPreset::Fastest ? "Fast"
                             : (cfg.video.qualityPreset == EncoderQualityPreset::Quality ? "Quality" : "Balanced");
        addRowText(row, tr("Encoder / Calidad", "Encoder / Quality"),
                   fmt::format("{} | {}", encoderDisplayName(cfg.video.encoder), qualName), 28.f, 170.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* encBtn = paimon::ui::makeButton(encoderDisplayName(cfg.video.encoder), [self]() {
            auto list = platformCaps().platformEncoders();
            if (list.empty()) return;
            auto& v = ObsManager::get().config().video;
            size_t next = 0;
            for (size_t i = 0; i < list.size(); ++i) {
                if (list[i] == v.encoder) { next = (i + 1) % list.size(); break; }
            }
            v.encoder = list[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Cyan, 120.f, 0.44f, "goldFont.fnt");
        encBtn->setPosition({kListW - 122.f, 14.f});
        menu->addChild(encBtn);

        auto* qBtn = paimon::ui::makeButton(qualName, [self]() {
            auto& v = ObsManager::get().config().video;
            v.qualityPreset = static_cast<EncoderQualityPreset>((static_cast<int>(v.qualityPreset) + 1) % 3);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 54.f, 0.44f, "goldFont.fnt");
        qBtn->setPosition({kListW - 32.f, 14.f});
        menu->addChild(qBtn);
    }

    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        std::string resStr = cfg.video.useNativeWindowSize
            ? tr("Nativa", "Native")
            : fmt::format("{}x{}", cfg.video.width, cfg.video.height);
        addRowText(row, tr("Resolucion y FPS", "Resolution & FPS"),
                   fmt::format("{} @ {} fps", resStr, cfg.video.fps), 28.f, 210.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* resBtn = paimon::ui::makeButton(resStr.c_str(), [self]() {
            auto& v = ObsManager::get().config().video;
            v.preset = ObsPreset::Custom;
            struct R { int w, h; bool nat; };
            static constexpr R kRes[] = {
                {1280, 720, false}, {1664, 936, false}, {1920, 1080, false},
                {2560, 1440, false}, {3840, 2160, false}, {1080, 1920, false}, {1920, 1080, true}
            };
            size_t next = 0;
            for (size_t i = 0; i < std::size(kRes); ++i) {
                if (v.useNativeWindowSize == kRes[i].nat &&
                    (v.useNativeWindowSize || (v.width == kRes[i].w && v.height == kRes[i].h))) {
                    next = (i + 1) % std::size(kRes);
                    break;
                }
            }
            v.width = kRes[next].w;
            v.height = kRes[next].h;
            v.useNativeWindowSize = kRes[next].nat;
            v.verticalShortsMode = (v.width < v.height);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 82.f, 0.48f, "goldFont.fnt");
        resBtn->setPosition({kListW - 102.f, 14.f});
        menu->addChild(resBtn);

        auto* fpsBtn = paimon::ui::makeButton(fmt::format("{}fps", cfg.video.fps).c_str(), [self]() {
            static constexpr int kFps[] = {30, 60, 90, 120, 144, 240};
            auto& v = ObsManager::get().config().video;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kFps); ++i) {
                if (v.fps == kFps[i]) { next = (i + 1) % std::size(kFps); break; }
            }
            v.fps = kFps[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Blue, 52.f, 0.48f, "goldFont.fnt");
        fpsBtn->setPosition({kListW - 32.f, 14.f});
        menu->addChild(fpsBtn);
    }

    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        char const* rcName = cfg.video.rateControl == RateControl::CBR ? "CBR"
                           : (cfg.video.rateControl == RateControl::VBR ? "VBR" : "CQP");
        addRowText(row, tr("Bitrate / Formato", "Bitrate / Container"),
                   cfg.video.rateControl == RateControl::CQP
                       ? fmt::format("CQP {} | {} {}", cfg.video.cqp, containerExtension(cfg.video.container), cfg.video.autoRemuxMp4 ? "+Remux" : "")
                       : fmt::format("{} {} kbps | {}", rcName, cfg.video.bitrateKbps, containerExtension(cfg.video.container)),
                   28.f, 195.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* rcBtn = paimon::ui::makeButton(rcName, [self]() {
            auto& v = ObsManager::get().config().video;
            v.rateControl = static_cast<RateControl>((static_cast<int>(v.rateControl) + 1) % 3);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 42.f, 0.48f, "goldFont.fnt");
        rcBtn->setPosition({kListW - 144.f, 14.f});
        menu->addChild(rcBtn);

        auto* brMinus = paimon::ui::makeButton("-", [self]() {
            auto& v = ObsManager::get().config().video;
            if (v.rateControl == RateControl::CQP) v.cqp = std::min(35, v.cqp + 2);
            else v.bitrateKbps = std::max(1500, v.bitrateKbps - 2000);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 24.f, 0.50f, "bigFont.fnt");
        brMinus->setPosition({kListW - 106.f, 14.f});
        menu->addChild(brMinus);

        auto* brPlus = paimon::ui::makeButton("+", [self]() {
            auto& v = ObsManager::get().config().video;
            if (v.rateControl == RateControl::CQP) v.cqp = std::max(12, v.cqp - 2);
            else v.bitrateKbps = std::min(80000, v.bitrateKbps + 2000);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 24.f, 0.50f, "bigFont.fnt");
        brPlus->setPosition({kListW - 78.f, 14.f});
        menu->addChild(brPlus);

        auto* contBtn = paimon::ui::makeButton(containerExtension(cfg.video.container), [self]() {
            auto& v = ObsManager::get().config().video;
            v.container = static_cast<OutputContainer>((static_cast<int>(v.container) + 1) % 4);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Blue, 52.f, 0.48f, "goldFont.fnt");
        setNativeButtonEnabled(contBtn, caps.supportsFfmpeg, paimon::ui::Btn::Blue);
        contBtn->setPosition({kListW - 32.f, 14.f});
        menu->addChild(contBtn);
    }

    // 3. Output Folder, Auto-Remux, Max Duration
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Carpeta / Remux / Limite", "Folder / Remux / Limit"),
                   fmt::format("Remux {} | Max {} | {}",
                               cfg.video.autoRemuxMp4 ? "ON" : "OFF",
                               cfg.video.maxRecordingMinutes > 0 ? fmt::format("{}m", cfg.video.maxRecordingMinutes) : "Inf",
                               paimon::paths::toUtf8(paimon::paths::fromUtf8(cfg.video.outputDir).filename())),
                   28.f, 190.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* remuxBtn = paimon::ui::makeButton("Remux", [self]() {
            auto& v = ObsManager::get().config().video;
            v.autoRemuxMp4 = !v.autoRemuxMp4;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.video.autoRemuxMp4 ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 50.f, 0.46f, "goldFont.fnt");
        remuxBtn->setPosition({kListW - 148.f, 14.f});
        menu->addChild(remuxBtn);

        auto* maxBtn = paimon::ui::makeButton(
            cfg.video.maxRecordingMinutes > 0 ? fmt::format("{}m", cfg.video.maxRecordingMinutes).c_str() : "Inf",
            [self]() {
                static constexpr int kMins[] = {0, 10, 30, 60, 120};
                auto& v = ObsManager::get().config().video;
                size_t next = 0;
                for (size_t i = 0; i < std::size(kMins); ++i) {
                    if (v.maxRecordingMinutes == kMins[i]) { next = (i + 1) % std::size(kMins); break; }
                }
                v.maxRecordingMinutes = kMins[next];
                ObsManager::get().saveConfig();
                Loader::get()->queueInMainThread([self]() {
                    if (auto p = self.lock()) p->rebuildTabBody(true);
                });
            }, paimon::ui::Btn::Gray, 42.f, 0.46f, "goldFont.fnt");
        maxBtn->setPosition({kListW - 96.f, 14.f});
        menu->addChild(maxBtn);

        auto* pickBtn = paimon::ui::makeButton(tr("Elegir", "Browse").c_str(), [self]() {
            pt::pickFolder([self](auto res) {
                if (!res || !res.unwrap().has_value()) return;
                ObsManager::get().config().video.outputDir = paimon::paths::toUtf8(*res.unwrap());
                ObsManager::get().saveConfig();
                Loader::get()->queueInMainThread([self]() {
                    if (auto p = self.lock()) p->rebuildTabBody(true);
                });
            });
        }, paimon::ui::Btn::Gray, 58.f, 0.46f, "goldFont.fnt");
        pickBtn->setPosition({kListW - 36.f, 14.f});
        menu->addChild(pickBtn);
    }

    // 4. Vertical Shorts + Floating HUD Corner + Toasts
    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        static char const* kCornerNames[] = {"TL", "TR", "BL", "BR"};
        char const* cornerStr = kCornerNames[std::clamp(cfg.floatingHudCorner, 0, 3)];
        addRowText(row, tr("Shorts 9:16 + HUD Flotante + Toasts", "Shorts 9:16 + Floating HUD + Toasts"),
                   fmt::format("HUD: {} ({}) | Toasts {}",
                               cfg.showFloatingHud ? "ON" : "OFF", cornerStr,
                               cfg.showReplayToasts ? "ON" : "OFF"),
                   28.f, 195.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* shortsBtn = paimon::ui::makeButton("9:16", [self]() {
            auto& v = ObsManager::get().config().video;
            v.verticalShortsMode = !v.verticalShortsMode;
            if (v.verticalShortsMode) { v.width = 1080; v.height = 1920; }
            else { v.width = 1920; v.height = 1080; }
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.video.verticalShortsMode ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 42.f, 0.46f, "goldFont.fnt");
        shortsBtn->setPosition({kListW - 150.f, 14.f});
        menu->addChild(shortsBtn);

        auto* cornerBtn = paimon::ui::makeButton(cornerStr, [self]() {
            auto& c = ObsManager::get().config();
            c.floatingHudCorner = (c.floatingHudCorner + 1) % 4;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 36.f, 0.46f, "goldFont.fnt");
        cornerBtn->setPosition({kListW - 104.f, 14.f});
        menu->addChild(cornerBtn);

        auto* toastBtn = paimon::ui::makeButton("Toast", [self]() {
            auto& c = ObsManager::get().config();
            c.showReplayToasts = !c.showReplayToasts;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.showReplayToasts ? paimon::ui::Btn::Blue : paimon::ui::Btn::Gray, 44.f, 0.44f, "goldFont.fnt");
        toastBtn->setPosition({kListW - 60.f, 14.f});
        menu->addChild(toastBtn);

        auto* hudTog = paimon::ui::makeToggle(cfg.showFloatingHud, [](bool on) {
            ObsManager::get().config().showFloatingHud = on;
            ObsManager::get().saveConfig();
        }, 0.54f);
        hudTog->setPosition({kListW - 22.f, 14.f});
        menu->addChild(hudTog);
    }

    // 5. Streaming Config (Desktop)
    addSectionRow(content, y, tr("Configuracion de Transmision (Live)", "Live Streaming Config"), idx);
    if (!caps.supportsStreaming) {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row,
            tr("Streaming RTMP/SRT solo disponible en PC", "Live RTMP/SRT streaming is Desktop-only"),
            tr("Usa Grabar y Smart Clips nativos en movil", "Use native Recording and Smart Clips on mobile"),
            28.f, 340.f);
        return;
    }

    {
        auto* row = makeStripeRow(content, y, 28.f, idx++);
        addRowText(row, tr("Plataforma / Bitrate", "Platform / Bitrate"),
                   fmt::format("{} | {} kbps | {}", streamServiceName(cfg.stream.service),
                               cfg.stream.streamBitrateKbps,
                               cfg.stream.simultaneousRecord ? "+REC" : "Stream Only"),
                   28.f, 170.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* svcBtn = paimon::ui::makeButton(streamServiceName(cfg.stream.service), [self]() {
            auto& s = ObsManager::get().config().stream;
            s.service = static_cast<StreamService>((static_cast<int>(s.service) + 1) % 7);
            s.serverUrl = streamServiceDefaultUrl(s.service);
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Cyan, 76.f, 0.46f, "goldFont.fnt");
        svcBtn->setPosition({kListW - 156.f, 14.f});
        menu->addChild(svcBtn);

        auto* sbrBtn = paimon::ui::makeButton(fmt::format("{}k", cfg.stream.streamBitrateKbps).c_str(), [self]() {
            static constexpr int kRates[] = {3500, 4500, 6000, 8000, 12000, 18000};
            auto& s = ObsManager::get().config().stream;
            size_t next = 0;
            for (size_t i = 0; i < std::size(kRates); ++i) {
                if (s.streamBitrateKbps == kRates[i]) { next = (i + 1) % std::size(kRates); break; }
            }
            s.streamBitrateKbps = kRates[next];
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, paimon::ui::Btn::Gray, 48.f, 0.46f, "goldFont.fnt");
        sbrBtn->setPosition({kListW - 88.f, 14.f});
        menu->addChild(sbrBtn);

        auto* simBtn = paimon::ui::makeButton("+REC", [self]() {
            auto& s = ObsManager::get().config().stream;
            s.simultaneousRecord = !s.simultaneousRecord;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.stream.simultaneousRecord ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 46.f, 0.46f, "goldFont.fnt");
        simBtn->setPosition({kListW - 34.f, 14.f});
        menu->addChild(simBtn);
    }

    {
        auto* row = makeStripeRow(content, y, 26.f, idx++);
        addRowText(row, tr("Baja Latencia y Reconexion", "Low Latency & Auto-Reconnect"),
                   fmt::format("LL {} | Reconnect {} ({}x)",
                               cfg.stream.lowLatency ? "ON" : "OFF",
                               cfg.stream.autoReconnect ? "ON" : "OFF",
                               cfg.stream.maxReconnectRetries),
                   26.f, 220.f);
        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu);

        auto* llBtn = paimon::ui::makeButton("LowLat", [self]() {
            auto& s = ObsManager::get().config().stream;
            s.lowLatency = !s.lowLatency;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.stream.lowLatency ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray, 54.f, 0.46f, "goldFont.fnt");
        llBtn->setPosition({kListW - 96.f, 13.f});
        menu->addChild(llBtn);

        auto* rcBtn = paimon::ui::makeButton("Reconn", [self]() {
            auto& s = ObsManager::get().config().stream;
            s.autoReconnect = !s.autoReconnect;
            ObsManager::get().saveConfig();
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) p->rebuildTabBody(true);
            });
        }, cfg.stream.autoReconnect ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 56.f, 0.46f, "goldFont.fnt");
        rcBtn->setPosition({kListW - 34.f, 13.f});
        menu->addChild(rcBtn);
    }

    {
        auto* row = makeStripeRow(content, y, 30.f, idx++);
        addRowText(row, "Server URL", "", 30.f, 80.f);
        m_streamUrlInput = geode::TextInput::create(260.f / 0.68f, "rtmp://...", "bigFont.fnt");
        if (m_streamUrlInput) {
            m_streamUrlInput->setScale(0.68f);
            m_streamUrlInput->setPosition({kListW - 138.f, 15.f});
            m_streamUrlInput->setString(cfg.stream.serverUrl);
            m_streamUrlInput->setCallback(paimon::ui::safeTextInputCallback<ObsStudioPopup>(
                this, &ObsStudioPopup::onStreamUrlChanged));
            row->addChild(m_streamUrlInput, 3);
            m_tabInputs.push_back(m_streamUrlInput);
        }
    }

    {
        auto* row = makeStripeRow(content, y, 30.f, idx++);
        addRowText(row, "Stream Key", "", 30.f, 80.f);
        m_streamKeyInput = geode::TextInput::create(210.f / 0.68f, "live_xxx...", "bigFont.fnt");
        if (m_streamKeyInput) {
            m_streamKeyInput->setScale(0.68f);
            m_streamKeyInput->setPosition({kListW - 163.f, 15.f});
            m_streamKeyInput->setPasswordMode(!m_showStreamKey);
            m_streamKeyInput->setString(cfg.stream.streamKey);
            m_streamKeyInput->setCallback(paimon::ui::safeTextInputCallback<ObsStudioPopup>(
                this, &ObsStudioPopup::onStreamKeyChanged));
            row->addChild(m_streamKeyInput, 3);
            m_tabInputs.push_back(m_streamKeyInput);
        }

        auto* menu = ObsClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu, 4);
        auto* eyeBtn = paimon::ui::makeButton(m_showStreamKey ? tr("Ocultar", "Hide").c_str() : tr("Ver", "Show").c_str(), [self]() {
            if (auto p = self.lock()) {
                p->syncTextInputsToConfig();
                p->m_showStreamKey = !p->m_showStreamKey;
                Loader::get()->queueInMainThread([self]() {
                    if (auto p2 = self.lock()) p2->rebuildTabBody(true);
                });
            }
        }, paimon::ui::Btn::Gray, 48.f, 0.46f, "goldFont.fnt");
        eyeBtn->setPosition({kListW - 28.f, 15.f});
        menu->addChild(eyeBtn);
    }
}

void ObsStudioPopup::updateLiveMetersAndSummary() {
    auto tel = ObsManager::get().snapshotTelemetry();
    auto const& cfg = ObsManager::get().config();
    auto const& caps = platformCaps();

    if (tel.recording != m_lastRecState || tel.streaming != m_lastStreamState ||
        tel.replayActive != m_lastReplayState || tel.paused != m_lastPausedState ||
        tel.reconnecting != m_lastReconnectingState) {
        rebuildFooter();
    }

    if (m_summaryTitle) {
        std::string title;
        ccColor3B col{95, 230, 255};
        if (tel.reconnecting) {
            title = fmt::format("RECONNECTING #{}", tel.reconnectAttempts);
            col = {255, 190, 75};
        } else if (tel.recording && tel.streaming) {
            title = fmt::format("REC+LIVE {}", fmtDuration(tel.recordElapsedSec));
            col = {255, 110, 110};
        } else if (tel.recording) {
            title = tel.paused
                ? fmt::format("PAUSED {}", fmtDuration(tel.recordElapsedSec))
                : fmt::format("REC {}", fmtDuration(tel.recordElapsedSec));
            col = tel.paused ? ccColor3B{255, 200, 80} : ccColor3B{255, 100, 100};
        } else if (tel.streaming) {
            title = fmt::format("LIVE {}", fmtDuration(tel.streamElapsedSec));
            col = {195, 130, 255};
        } else if (tel.replayActive) {
            title = fmt::format("REPLAY {:.0f}s", tel.replayBufferedSec);
            col = {95, 230, 255};
        } else {
            title = "OBS READY";
            col = {140, 255, 150};
        }
        m_summaryTitle->setString(title.c_str());
        m_summaryTitle->setColor(col);
        m_summaryTitle->setScale(0.45f);
        paimon::ui::shrinkLabelToFit(m_summaryTitle, 190.f);
    }

    if (m_summarySub) {
        int dispW = tel.activeWidth > 0 ? tel.activeWidth : cfg.video.width;
        int dispH = tel.activeHeight > 0 ? tel.activeHeight : cfg.video.height;
        std::string sub = fmt::format("{}x{}@{} | {} | Drop {}",
                                      dispW, dispH, cfg.video.fps,
                                      tel.activeEncoderName, tel.droppedFrames);
        m_summarySub->setString(sub.c_str());
        m_summarySub->setScale(0.35f);
        paimon::ui::shrinkLabelToFit(m_summarySub, 210.f);
    }

    if (m_chipRight1) {
        m_chipRight1->setString(fmt::format("{:.0f} fps", tel.encodedFps).c_str());
    }
    if (m_chipRight2) {
        m_chipRight2->setString(fmt::format("{:.1f}ms / {:.1f}MB",
                                            tel.captureAvgMs + tel.encodeAvgMs,
                                            tel.outputBytes / 1048576.0).c_str());
    }

    if (m_footerStatus) {
        if (!tel.lastError.empty()) {
            m_footerStatus->setString(tel.lastError.c_str());
            m_footerStatus->setColor({255, 110, 110});
        } else if (tel.replayActive) {
            m_footerStatus->setString(fmt::format("RAM {:.1f}MB", tel.replayRamBytes / 1048576.0).c_str());
            m_footerStatus->setColor({150, 230, 255});
        } else {
            m_footerStatus->setString(cfg.uiFilter.onlyHideInOutput
                ? tr("UI: Solo en OBS", "UI: OBS Only").c_str()
                : tr("UI: Pantalla+OBS", "UI: Screen+OBS").c_str());
            m_footerStatus->setColor({255, 220, 130});
        }
        m_footerStatus->setScale(0.38f);
        paimon::ui::shrinkLabelToFit(m_footerStatus, 114.f);
    }

    auto setMeter = [](CCLayerColor* bar, CCLabelBMFont* dbLbl, float db, bool muted) {
        if (bar) {
            float norm = muted ? 0.f : std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
            bar->setContentSize({std::max(1.f, norm * 92.f), 7.f});
            if (muted) bar->setColor({110, 110, 120});
            else if (norm > 0.85f) bar->setColor({255, 85, 85});
            else if (norm > 0.65f) bar->setColor({255, 210, 80});
            else bar->setColor({75, 235, 115});
        }
        if (dbLbl) {
            if (muted) {
                dbLbl->setString("MUTE");
                dbLbl->setColor({170, 170, 180});
            } else {
                dbLbl->setString(fmt::format("{:.0f} dB", db).c_str());
                dbLbl->setColor(db > -6.f ? ccColor3B{255, 120, 120} : ccColor3B{245, 235, 200});
            }
        }
    };
    setMeter(m_gameMeter, m_gameDbLbl, tel.gamePeakDb, cfg.audio.game.muted);
    setMeter(m_micMeter, m_micDbLbl, tel.micPeakDb,
             !caps.supportsMicCapture || cfg.audio.mic.muted || !cfg.audio.mic.enabled);
    setMeter(m_deskMeter, m_deskDbLbl, tel.desktopPeakDb,
             !caps.supportsDesktopAudio || cfg.audio.desktop.muted || !cfg.audio.desktop.enabled);
}

void ObsStudioPopup::update(float dt) {
    PaimonPopup::update(dt);
    m_meterAccum += dt;
    if (m_meterAccum >= 0.05f) {
        m_meterAccum = 0.f;
        updateLiveMetersAndSummary();
    }
}

ObsStudioPopup::~ObsStudioPopup() {
    if (s_instance == this) s_instance = nullptr;
}

void ObsStudioPopup::onExit() {
    this->unscheduleUpdate();
    if (s_instance == this) s_instance = nullptr;
    PaimonPopup::onExit();
}

void ObsStudioPopup::cleanup() {
    if (s_instance == this) s_instance = nullptr;
    PaimonPopup::cleanup();
}

void ObsStudioPopup::onClose(CCObject* sender) {
    syncTextInputsToConfig();
    ObsManager::get().saveConfig();
    ObsManager::get().setStudioOpen(false);
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_streamUrlInput = nullptr;
    m_streamKeyInput = nullptr;
    m_tabInputs.clear();
    if (s_instance == this) s_instance = nullptr;
    PaimonPopup::onClose(sender);
}

} // namespace paimon::obs
