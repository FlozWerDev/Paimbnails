#include "../../../utils/FilesystemPath.hpp"
#include "QuickButtonImagePopup.hpp"

#include "QuickButtonEditKit.hpp"
#include "RadialVisuals.hpp"
#include "../services/QuickButtonSfx.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/utils/string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace geode::prelude;

namespace paimon::quickhub {

QuickButtonImagePopup* QuickButtonImagePopup::create(
    CustomQuickButton* target, std::function<void()> onChanged) {
    if (!target) return nullptr;
    auto* ret = new QuickButtonImagePopup();
    ret->m_target = target;
    ret->m_onChanged = std::move(onChanged);
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void QuickButtonImagePopup::changed() {
    if (m_onChanged) m_onChanged();
    refresh();
}

bool QuickButtonImagePopup::init() {
    if (!PaimonPopup::init(360.f, 272.f)) return false;
    paimon::markDynamicPopup(this);
    using paimon::loc::tx;
    this->setTitle(tx("Imagen del boton", "Button image"));
    this->addCorners();
    this->addInfoButton(tx("Imagen del boton", "Button image"),
        tx("Pon una imagen propia sobre el boton rapido, o vuelve al <cy>frame del juego</c>.\n\n"
           "<cj>Tamaño</c> y <cj>Giro</c> se ajustan con los botones -/+. <cg>FlipX/FlipY</c> "
           "voltean la imagen; <co>Cero</c> deja giro y tamaño al valor base. La <cy>vista "
           "previa</c> de arriba se actualiza al instante.",
           "Set a custom image on the quick button, or revert to the <cy>game frame</c>.\n\n"
           "<cj>Size</c> and <cj>Rotation</c> adjust with the -/+ buttons. <cg>FlipX/FlipY</c> "
           "flip the image; <co>Reset</c> restores base rotation and size. The <cy>preview</c> "
           "above updates live."));

    namespace ui = paimon::ui;
    auto size = m_mainLayer->getContentSize();
    float cx = size.width * 0.5f;

    if (auto* inset = ui::makeInset({96.f, 96.f}, 110)) {
        inset->setPosition({cx - 48.f, 208.f - 48.f});
        m_mainLayer->addChild(inset, 1);
    }

    m_thumb = CCNode::create();
    m_thumb->setPosition({cx, 208.f});
    m_mainLayer->addChild(m_thumb, 2);

    m_menu = CCMenu::create();
    m_menu->setPosition({0.f, 0.f});
    m_menu->setContentSize(size);
    m_mainLayer->addChild(m_menu, 3);

    auto addBtn = [&](char const* label, bool selected, CCPoint pos, auto cb) {
        auto* item = makeMiniButton(label, selected, std::move(cb));
        item->setPosition(pos);
        m_menu->addChild(item);
        return item;
    };

    auto heading = [&](char const* text, float y) {
        auto* label = ui::makeTitle(text, 300.f, 0.4f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({10.f, y});
        m_mainLayer->addChild(label, 2);
    };

    heading(tx("Fuente", "Source"), 168.f);
    addBtn(tx("Elegir PNG/JPG", "Choose PNG/JPG"), false, {cx - 46.f, 168.f}, [this] { onChooseFile(); });
    addBtn(tx("Frame del juego", "Game frame"), false, {cx + 90.f, 168.f}, [this] {
        m_target->imagePath.clear();
        changed();
    });

    auto addStepper = [&](char const* minus, char const* plus, float y,
                          std::function<void(int)> step) {
        addBtn(minus, false, {cx - 90.f, y}, [step] { step(-1); });
        addBtn(plus, false, {cx + 90.f, y}, [step] { step(1); });
    };
    addStepper("-", "+", 138.f, [this](int d) {
        m_target->imageScale = std::clamp(m_target->imageScale + d * 0.1f, 0.2f, 3.f);
        changed();
    });
    addStepper("-15", "+15", 112.f, [this](int d) {
        float r = m_target->imageRotation + d * 15.f;
        while (r > 180.f) r -= 360.f;
        while (r < -180.f) r += 360.f;
        m_target->imageRotation = r;
        changed();
    });

    heading(tx("Opciones", "Options"), 100.f);
    addBtn("FlipX", m_target->imageFlipX, {cx - 92.f, 86.f}, [this] {
        m_target->imageFlipX = !m_target->imageFlipX;
        changed();
    });
    addBtn("FlipY", m_target->imageFlipY, {cx - 20.f, 86.f}, [this] {
        m_target->imageFlipY = !m_target->imageFlipY;
        changed();
    });
    addBtn(tx("Cero", "Reset"), false, {cx + 52.f, 86.f}, [this] {
        m_target->imageRotation = 0.f;
        m_target->imageScale = 1.f;
        changed();
    });
    addBtn(tx("Quitar", "Remove"), false, {cx + 120.f, 86.f}, [this] {
        m_target->imagePath.clear();
        changed();
    });

    m_scaleValue = ui::makeLabel("", 90.f, 0.5f, ui::palette::gold);
    m_scaleValue->setPosition({cx, 138.f});
    m_mainLayer->addChild(m_scaleValue, 2);

    m_rotValue = ui::makeLabel("", 90.f, 0.5f, ui::palette::gold);
    m_rotValue->setPosition({cx, 112.f});
    m_mainLayer->addChild(m_rotValue, 2);

    auto* cap1 = ui::makeLabel(tx("Tamaño", "Size"), 100.f, 0.4f);
    cap1->setPosition({cx - 150.f, 138.f});
    cap1->setAnchorPoint({0.f, 0.5f});
    m_mainLayer->addChild(cap1, 2);

    auto* cap2 = ui::makeLabel(tx("Giro", "Rotation"), 100.f, 0.4f);
    cap2->setPosition({cx - 150.f, 112.f});
    cap2->setAnchorPoint({0.f, 0.5f});
    m_mainLayer->addChild(cap2, 2);

    auto* doneBtn = ui::makeButton(tx("Listo", "Done"), [this] { this->keyBackClicked(); },
        ui::Btn::Green, 0.f, 0.6f);
    m_buttonMenu->addChildAtPosition(doneBtn, Anchor::Bottom, ccp(0.f, 22.f));

    refresh();
    return true;
}

void QuickButtonImagePopup::refresh() {
    if (m_thumb) {
        m_thumb->removeAllChildren();
        auto badge = makeRadialBadge(toRadialDef(*m_target), m_target->shape, 52.f);
        if (badge.ring) badge.ring->setVisible(true);
        m_thumb->addChild(badge.root);
    }
    if (m_scaleValue) {
        m_scaleValue->setString(
            fmt::format("{}%", static_cast<int>(std::round(m_target->imageScale * 100.f))).c_str());
    }
    if (m_rotValue) {
        m_rotValue->setString(
            fmt::format("{} deg", static_cast<int>(std::round(m_target->imageRotation))).c_str());
    }
    // flipx/flipy highlight pins at open (see init); thumb and parent preview update live.
}

void QuickButtonImagePopup::onChooseFile() {
    WeakRef<QuickButtonImagePopup> self = this;
    pt::pickImage([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto opt = std::move(result).unwrapOr(std::nullopt);
        if (!opt.has_value() || opt->empty()) return;
        auto* p = static_cast<QuickButtonImagePopup*>(popup.data());
        p->importImage(*opt);
    });
}

void QuickButtonImagePopup::importImage(std::filesystem::path const& src) {
    std::string stem = m_target->id.empty() ? m_target->name : m_target->id;
    std::string dest = importFileToConfigDir(
        src, quickHubImagesDir(), stem,
        [](std::filesystem::path const& srcPath, std::string const& destStr) {
            auto ext = geode::utils::string::toLower(
                paimon::paths::toUtf8(srcPath.extension()));
            if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".webp") {
                PaimonNotify::show(paimon::loc::tx("Usa un PNG o JPG.", "Use a PNG or JPG."), NotificationIcon::Warning);
                return false;
            }
            std::error_code ec;
            auto fsize = std::filesystem::file_size(srcPath, ec);
            if (!ec && fsize > 8 * 1024 * 1024) {
                PaimonNotify::show(paimon::loc::tx("Imagen muy pesada (max 8 MB).", "Image too large (max 8 MB)."), NotificationIcon::Warning);
                return false;
            }
            // check cocos really loads it.
            bool ok = false;
            if (auto* tex = cocos2d::CCTextureCache::sharedTextureCache()->addImage(destStr.c_str(), false)) {
                auto px = tex->getContentSizeInPixels();
                ok = px.width > 2.f || px.height > 2.f;
            }
            if (!ok) {
                PaimonNotify::show(paimon::loc::tx("Ese archivo no es una imagen valida.", "That file is not a valid image."), NotificationIcon::Error);
                return false;
            }
            return true;
        });
    if (dest.empty()) return;
    m_target->imagePath = std::move(dest);
    changed();
}

} // namespace paimon::quickhub
