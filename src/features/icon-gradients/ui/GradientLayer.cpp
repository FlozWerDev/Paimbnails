#include "ColorSelectLayer.hpp"
#include "GradientAnimationPopup.hpp"
#include "GradientLayer.hpp"
#include "LoadLayer.hpp"
#include "PointsLayer.hpp"

#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "../services/GradientImage.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../core/Settings.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../smooth-scroll/services/SmoothScrollController.hpp"

#include <Geode/loader/Dispatch.hpp>
#include <Geode/ui/Layout.hpp>
#include <cmath>
#include <utility>

using namespace geode::prelude;
using namespace paimon::icon_gradients;

static paimon::SafeNodeHandle<GradientLayer>& activeGradientLayer() {
    static auto* s_active = new paimon::SafeNodeHandle<GradientLayer>();
    return *s_active;
}

static bool isLiveGradientLayer(GradientLayer* g) {
    return g && g->isRunning() && g->getParent();
}

$on_mod(Loaded) {

    listenForSettingChanges<bool>(kSettingEnabled, [](bool) {
        if (auto layerRef = activeGradientLayer().lock(); isLiveGradientLayer(layerRef.data())) {
            layerRef->updateGarage();
        }
    });

    listenForSettingChanges<float>(kSettingPointScale, [](float value) {
        if (auto layerRef = activeGradientLayer().lock(); isLiveGradientLayer(layerRef.data())) {
            layerRef->updatePointScale(value);
        }
    });

    listenForSettingChanges<bool>(kSettingDisable2P, [](bool value) {
        auto layerRef = activeGradientLayer().lock();
        if (!isLiveGradientLayer(layerRef.data())) return;

        if (value) layerRef->updatePlayer(false);

        layerRef->updatePlayerToggle();
        layerRef->updateGarage();
    });

    listenForSettingChanges<bool>(kSettingSeparate2P, [](bool value) {
        auto layerRef = activeGradientLayer().lock();
        if (!isLiveGradientLayer(layerRef.data())) return;

        if (!value) layerRef->updatePlayer(false);

        layerRef->updatePlayerToggle();
        layerRef->updateGarage();
    });

    listenForSettingChanges<bool>(kSettingIncreaseTolerance, [](bool) {
        auto layerRef = activeGradientLayer().lock();
        if (!isLiveGradientLayer(layerRef.data())) return;

        layerRef->updatePlayer(false); layerRef->updatePlayerToggle();
        layerRef->updateGarage();
    });

    MouseMoveEvent().listen([](int32_t, int32_t) {
        if (auto layerRef = activeGradientLayer().lock(); isLiveGradientLayer(layerRef.data())) {
            layerRef->updateHover();
        }
    }).leak();
}

GradientLayer::~GradientLayer() {
    updateGarage();
    if (activeGradientLayer().get() == this) {
        activeGradientLayer().reset();
    }
    m_pointsLayer.reset();
}

void GradientLayer::onExit() {
    if (activeGradientLayer().get() == this) {
        activeGradientLayer().reset();
    }
    PaimonPopup::onExit();
}

void GradientLayer::cleanup() {
    if (activeGradientLayer().get() == this) {
        activeGradientLayer().reset();
    }
    m_pointsLayer.reset();
    PaimonPopup::cleanup();
}

void GradientLayer::updateHover() {
    if (!isLiveGradientLayer(this)) return;
    if (auto points = m_pointsLayer.lock(); points && points->isRunning() && points->getParent()) {
        points->updateHover(getMousePos());
    }
}

void GradientLayer::updatePointOpacity(int value) {
    if (auto points = m_pointsLayer.lock()) points->updatePointOpacity(value);
}

void GradientLayer::updatePointScale(float value) {
    if (auto points = m_pointsLayer.lock()) points->updatePointScale(value);
}

void GradientLayer::updateGarage() {
    if (auto garage = m_garage.lock(); garage && garage->getParent()) {
        garage->updateGradient();
    }
}

void GradientLayer::updatePlayer(bool secondPlayer) {
    m_isSecondPlayer = secondPlayer;

    if (auto* pl = m_pointsLayer.get()) {
        pl->setPlayerFrame(m_selectedButton->getType());
    }

    // refresh every icon for the active player.
    for (IconButton* button : m_buttons) {
        // locked state follows whatever each icon has saved.
        button->setLocked(Mod::get()->hasSavedValue(GradientUtils::getConfigKey(button->getType(), m_isSecondPlayer)), true);
        button->updateSprite(m_isSecondPlayer);
    }

    load(m_selectedButton->getType(), m_currentColor, true, true, true);

    updateGlowToggle(); updateWhiteToggle();
}

void GradientLayer::updateWhiteToggle() {
    auto* pl = m_pointsLayer.get();
    SimplePlayer* icon = pl ? pl->getIcon() : nullptr;
    if (!icon) return;
    GJRobotSprite* otherSprite = nullptr;

    IconType iconType = m_selectedButton->getType();

    // only robots, spiders and detailed icons carry a white layer.
    bool hasWhite = false;

    if (iconType == IconType::Robot || iconType == IconType::Spider) {
        if (icon->m_robotSprite) {
            if (icon->m_robotSprite->isVisible()) otherSprite = icon->m_robotSprite;
        }
        if (icon->m_spiderSprite) {
            if (icon->m_spiderSprite->isVisible()) otherSprite = icon->m_spiderSprite;
        }

        if (otherSprite && otherSprite->m_extraSprite) {
            hasWhite = otherSprite->m_extraSprite->isVisible();
        }
    } else {
        if (icon->m_detailSprite) {
            hasWhite = icon->m_detailSprite->isVisible();
        }
    }

    // no white layer, no toggle.
    m_whiteColorToggle->setForceDisabled(!hasWhite);
}

void GradientLayer::updateColorToggles() {
    bool isGlowActive = GameManager::get()->getPlayerGlow();
    if (m_isSecondPlayer) {
        if (sdiEnabled()) {
            isGlowActive = sdiSaved<bool>("glow", false);
        }
    }

    bool glowStuck = m_glowColorToggle->isSelected() && !isGlowActive;
    bool whiteStuck = m_whiteColorToggle->isSelected() && !m_whiteColorToggle->isEnabled();

    if (glowStuck || whiteStuck) {
        onColorToggle(m_mainColorToggle);

        Loader::get()->queueInMainThread([self = Ref(this)] {
            if (!self || !self->getParent()) return;
            if (auto points = self->m_pointsLayer.lock()) points->selectFirst();
        });
    }
}

void GradientLayer::updateGlowToggle() {
    bool isGlowActive = GameManager::get()->getPlayerGlow();
    if (m_isSecondPlayer) {
        if (sdiEnabled()) {
            isGlowActive = sdiSaved<bool>("glow", false);
        }
    }

    updateColorToggles(); m_glowColorToggle->setForceDisabled(!isGlowActive);
}

void GradientLayer::updatePlayerToggle() {
    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!self || !self->getParent() || !self->m_playerToggle) return;
        bool const separate = GradientCache::is2PSeparate();
        self->m_playerToggle->setVisible(separate); self->m_playerToggle->toggle(false);
        if (self->m_playerCaption) self->m_playerCaption->setVisible(separate);
    });
}

bool GradientLayer::isSecondPlayer() { return m_isSecondPlayer; }

void GradientLayer::pointMoved() { save(); updateGradient(false, false, false, true); }

void GradientLayer::pointSelected(CCNode* point) {
    // mirror the focused point across the picker and the selector.
    ccColor3B color = static_cast<ColorNode*>(point)->getColor();
    m_picker->setColor(color);
    m_colorSelector->setColor(color, 0.15f);
}

void GradientLayer::pointReleased() { updateGarage(); }

void GradientLayer::setRGBInputs(ccColor3B color) {
    // one writer for the three numeric fields.
    if (m_rInput) m_rInput->setString(std::to_string(color.r).c_str());
    if (m_gInput) m_gInput->setString(std::to_string(color.g).c_str());
    if (m_bInput) m_bInput->setString(std::to_string(color.b).c_str());
}

void GradientLayer::colorSelected(const ccColor3B& color) {
    setRGBInputs(color);

    onRGBInputChanged();
}

GradientLayer* GradientLayer::create() {
    auto ret = new GradientLayer();

    if (!ret->init()) {
        delete ret;
        return nullptr;
    }

    ret->autorelease();
    activeGradientLayer().reset(ret);
    return ret;
}

// one icon button repainted for the active channel.
void GradientLayer::paintButton(IconButton* button, bool force, bool transition, bool all) {
    button->applyGradient(force, m_currentColor, transition, all, m_isSecondPlayer);
    button->setColor(m_currentColor, false, m_isSecondPlayer);
}

void GradientLayer::updateGradient(bool force, bool all, bool transition, bool light) {
    m_currentConfig = GradientUtils::getSavedConfig(m_selectedButton->getType(), m_currentColor, m_isSecondPlayer);
    auto* pl = m_pointsLayer.get();

    // drag ticks only refresh the preview and active toggle to keep the editor responsive.
    if (light) {
        if (pl) pl->updateGradient(m_currentConfig, m_currentColor, force);

        switch (m_currentColor) {
            case ColorType::Main: m_mainColorToggle->applyGradient(m_currentConfig, force, transition); break;
            case ColorType::Secondary: m_secondaryColorToggle->applyGradient(m_currentConfig, force, transition); break;
            case ColorType::Glow: m_glowColorToggle->applyGradient(m_currentConfig, force, transition); break;
            case ColorType::White: m_whiteColorToggle->applyGradient(m_currentConfig, force, transition); break;
            case ColorType::Line: m_lineColorToggle->applyGradient(m_currentConfig, force, transition); break;
        }

        return;
    }

    updateGarage();

    Gradient gradient = GradientUtils::getGradient(m_selectedButton->getType(), m_isSecondPlayer);

    if (all) {
        // every channel preview from its config slot.
        std::pair<ColorToggle*, GradientConfig const*> previews[] = {
            {m_mainColorToggle, &gradient.main},
            {m_secondaryColorToggle, &gradient.secondary},
            {m_glowColorToggle, &gradient.glow},
            {m_whiteColorToggle, &gradient.white},
            {m_lineColorToggle, &gradient.line},
        };

        for (auto const& [toggle, cfg] : previews) {
            if (pl) pl->updateGradient(*cfg, toggle->getColorType(), force);
            toggle->applyGradient(*cfg, force, transition);
        }
    } else {
        if (pl) pl->updateGradient(m_currentConfig, m_currentColor, force);
    }

    for (IconButton* button : m_buttons) paintButton(button, force, transition, all);
}

void GradientLayer::updateCountLabel() {
    int const count = m_pointsLayer ? m_pointsLayer.get()->getPointCount() : 0;
    m_countLabel->setString(fmt::format("{} / 24", count).c_str());
    m_countLabel->setOpacity(170);
}

void GradientLayer::updateUI() {
    m_currentConfig = GradientUtils::getSavedConfig(m_selectedButton->getType(), m_currentColor, m_isSecondPlayer);

    bool hasPoints = m_currentConfig.points.size() > 0;
    bool canAddPoints = m_currentConfig.points.size() < 24;
    bool canPaste = !GradientCache::getCopiedConfig().points.empty();

    // each action mirrors its availability in its opacity.
    m_addButton->setEnabled(canAddPoints); m_addButton->setOpacity(canAddPoints ? 255 : 140);
    m_removeButton->setEnabled(hasPoints); m_removeButton->setOpacity(hasPoints ? 255 : 140);
    m_copyButton->setEnabled(hasPoints); m_copyButton->setOpacity(hasPoints ? 255 : 140);
    m_saveButton->setEnabled(hasPoints); m_saveButton->setOpacity(hasPoints ? 255 : 140);
    m_hideToggle->setEnabled(hasPoints); m_hideToggle->setOpacity(hasPoints ? 255 : 110);
    m_pasteButton->setEnabled(canPaste); m_pasteButton->setOpacity(canPaste ? 255 : 140);

    m_colorSelector->setEnabled(hasPoints);
    m_picker->setEnabled(hasPoints);
    // the rgb fields share one state.
    if (m_rInput) m_rInput->setEnabled(hasPoints);
    if (m_gInput) m_gInput->setEnabled(hasPoints);
    if (m_bInput) m_bInput->setEnabled(hasPoints);

    if (auto* pl = m_pointsLayer.get()) {
        pl->setPointsHidden(m_pointsHidden, 0.f);
    }

    updateCountLabel();
    updateWhiteToggle();
}

// re-show hidden points before edits that need them visible.
void GradientLayer::unhidePoints() {
    if (!m_pointsHidden) return;

    onHideToggle(nullptr);
    m_hideToggle->toggle(false);
}

// persist and repaint everything after a point edit.
void GradientLayer::refresh() {
    save(); updateUI();
    updateGradient(); updateCountLabel();
}

void GradientLayer::onAddPoint(CCObject*) {
    auto* pl = m_pointsLayer.get();
    if (!pl || pl->getPointCount() >= 24) return;

    pl->addPoint();
    pl->selectLast();
    if (auto* sel = pl->getSelectedPoint()) {
        sel->flash();
    }

    unhidePoints();

    ccColor3B color = GradientUtils::getPlayerColor(m_currentColor, m_isSecondPlayer);

    if (auto* sel = pl->getSelectedPoint()) {
        sel->setColor(color);
    }
    m_picker->setColor(color);
    m_colorSelector->setColor(color, 0.15f);

    refresh();
}

void GradientLayer::onRemovePoint(CCObject*) {
    auto* pl = m_pointsLayer.get();
    if (!pl) return;
    pl->removeSelected();
    pl->selectLast();

    if (pl->getPointCount() <= 0) unhidePoints();

    refresh();
}

void GradientLayer::onAnimations(CCObject*) {
    if (auto popup = GradientAnimationPopup::create(m_selectedButton->getType(), m_isSecondPlayer)) {
        popup->show();
    }
}

void GradientLayer::onCopy(CCObject*) {
    auto* pl = m_pointsLayer.get();
    if (!pl) return;
    // snapshot the live points plus the current shape.
    auto points = pl->getPoints();
    GradientCache::setCopiedConfig({std::move(points), m_currentConfig.isLinear});

    updateUI();
}

void GradientLayer::onPaste(CCObject*) {
    load(GradientCache::getCopiedConfig());
}

void GradientLayer::load(GradientConfig config) {
    // empty drops carry nothing to apply.
    if (config.points.empty()) return;

    save(config, m_currentColor); load(m_selectedButton->getType(), m_currentColor, true, true, true);
}

void GradientLayer::onSave(CCObject*) {
    auto* pl = m_pointsLayer.get();
    if (!pl) return;
    m_currentConfig.points = pl->getPoints();

    if (GradientUtils::isGradientSaved(m_currentConfig)) {
        return Notification::create("Gradient is already saved", NotificationIcon::Error, 0.1f)->show();
    }

    GradientUtils::saveConfig(m_currentConfig, kSavedGradientsKey, "");

    // confirm the new library entry.
    auto toast = Notification::create("Gradient saved", NotificationIcon::Success, 0.1f);
    toast->show();
}

void GradientLayer::onLoad(CCObject*) { LoadLayer::create(this)->show(); }

void GradientLayer::load(IconType type, ColorType colorType, bool force, bool all, bool transition) {
    GradientConfig previousConfig = m_currentConfig;

    m_currentConfig = GradientUtils::getSavedConfig(type, colorType, m_isSecondPlayer);

    if (auto* pl = m_pointsLayer.get()) {
        pl->loadPoints(m_currentConfig, previousConfig != m_currentConfig && transition);
    }

    for (IconButton* button : m_buttons)
        if (type == button->getType()) { button->setSelected(true); break; }

    updateUI();
    updateGradient(force, all, transition);

    bool linear = m_currentConfig.isLinear;
    m_linearToggle->toggle(linear);
    m_radialToggle->toggle(!linear);
    m_dotToggle->toggle(m_selectedButton->isLocked());
}

void GradientLayer::save() {
    auto* pl = m_pointsLayer.get();
    if (!pl) return;
    auto points = pl->getPoints();
    m_currentConfig.points = std::move(points);
    save(m_currentConfig, m_currentColor);
}

void GradientLayer::save(GradientConfig config, ColorType colorType) {
    if (!m_selectedButton) return;

    std::string id = GradientUtils::getConfigKey(m_selectedButton->getType(), m_isSecondPlayer);

    std::string color = "color" + std::to_string(colorType);

    GradientUtils::saveConfig(config, id, color);
}

void GradientLayer::onIconButton(CCObject* sender) {
    IconButton* button = static_cast<IconButton*>(sender);

    if (button == m_selectedButton) return;

    IconType type = button->getType();
    if (auto* pl = m_pointsLayer.get()) {
        pl->setPlayerFrame(type);
    }
    m_dotToggle->toggle(button->isLocked());
    button->setSelected(true);

    if (m_selectedButton && m_selectedButton != button) m_selectedButton->setSelected(false);

    m_selectedButton = button;

    load(type, m_currentColor, true, true, true);

    GradientCache::setLastSelected(type);

    updateColorToggles();
}

void GradientLayer::onTypeToggle(CCObject* sender) {
    // mutually exclusive radio toggle between Linear and Radial gradient interpolation modes.
    CCMenuItemToggler* toggler = static_cast<CCMenuItemToggler*>(sender);

    bool isLinear = toggler == m_linearToggle;

    if (isLinear == m_currentConfig.isLinear) return toggler->toggle(!toggler->isToggled());

    m_linearToggle->toggle(false); m_radialToggle->toggle(false);

    m_currentConfig.isLinear = isLinear;

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!self || !self->getParent() || !self->m_linearToggle || !self->m_radialToggle) return;
        bool linear = self->m_currentConfig.isLinear;
        self->m_linearToggle->toggle(linear);
        self->m_radialToggle->toggle(!linear);
    });

    save();
    updateGradient(true, false, true);
}

void GradientLayer::onImage(CCObject*) {
    auto* pl = m_pointsLayer.get();
    if (!pl) return;
    if (!pl->getSelectedPoint()) pl->selectLast();
    if (!pl->getSelectedPoint()) onAddPoint(nullptr);
    auto selected = pl->getSelectedPoint();
    if (!selected) return;
    paimon::SafeNodeHandle<GradientLayer> self(this);
    paimon::SafeNodeHandle<ColorNode> point(selected);
    auto type = m_selectedButton->getType();
    auto color = m_currentColor;
    auto secondPlayer = m_isSecondPlayer;
    pt::pickImage([self, point, type, color, secondPlayer](Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        auto node = point.lock();
        if (!popup || !popup->getParent() || !node || node->getParent() != popup->m_pointsLayer.get()) return;
        if (popup->m_selectedButton->getType() != type || popup->m_currentColor != color ||
            popup->m_isSecondPlayer != secondPlayer) return;
        if (result.isErr()) {
            Notification::create("Could not open image", NotificationIcon::Error)->show();
            return;
        }
        auto path = std::move(result).unwrapOr(std::nullopt);
        if (!path) return;
        auto imported = paimon::assets::importToBucket(*path, "icon-gradients", paimon::assets::Kind::Image);
        if (!imported.success || imported.path.empty()) {
            Notification::create("Could not import image", NotificationIcon::Error)->show();
            return;
        }
        auto imagePath = paimon::assets::normalizePathString(imported.path);
        // validate the same decoder and atlas used by the renderer before saving.
        auto atlas = getGradientImageAtlas({SimplePoint{{0, 0}, ccWHITE, imagePath}});
        if (!atlas || !atlas->slots.contains(imagePath)) {
            Notification::create("Unsupported image. Try PNG or JPG", NotificationIcon::Error)->show();
            return;
        }
        node->setImagePath(imagePath);
        popup->save();
        popup->updateUI();
        popup->updateGradient(true, false, false);
        Notification::create("Image set for this point", NotificationIcon::Success)->show();
    });
}

void GradientLayer::onPointColor(CCObject*) {
    auto* pl = m_pointsLayer.get();
    auto point = pl ? pl->getSelectedPoint() : nullptr;
    if (!point) return;
    point->setImagePath("");
    save();
    updateGradient(true, false, false);
}

void GradientLayer::onLockToggle(CCObject*) {
    if (!m_selectedButton) return;

    if (!m_selectedButton->isLocked()) {
        m_selectedButton->setLocked(true);
    } else {
        std::string id = GradientUtils::getConfigKey(m_selectedButton->getType(), m_isSecondPlayer);

        if (Mod::get()->hasSavedValue(id)) Mod::get()->getSaveContainer().erase(id);

        bool locked = !m_selectedButton->isLocked();

        m_selectedButton->setLocked(locked);

        load(m_selectedButton->getType(), m_currentColor, true, true, true);

        Loader::get()->queueInMainThread([self = Ref(this), locked] {
            if (!self || !self->getParent() || !self->m_dotToggle) return;
            self->m_dotToggle->toggle(locked);
        });
    }
}

void GradientLayer::onColorToggle(CCObject* sender) {
    ColorToggle* toggle = static_cast<ColorToggle*>(sender);

    if (!toggle->isEnabled()) return;

    ColorToggle* channels[] = {m_mainColorToggle, m_secondaryColorToggle, m_glowColorToggle, m_whiteColorToggle, m_lineColorToggle};

    for (ColorToggle* channel : channels)
        if (toggle == channel && channel->isSelected()) return;

    for (ColorToggle* channel : channels) channel->setSelected(false);

    // activate selected channel (main/secondary/glow/white/line) and reload gradient points with transition animation.
    toggle->setSelected(true); m_currentColor = toggle->getColorType();

    load(m_selectedButton->getType(), m_currentColor, true, true, true);
}

void GradientLayer::onColorSelector(CCObject*) {
    // standalone picker for the active channel.
    ColorSelectLayer::create(this)->show();
}

void GradientLayer::onPlayerToggle(PlayerToggle* toggle) { updatePlayer(toggle->isToggled()); }

void GradientLayer::onHideToggle(CCObject*) {
    bool hidden = !m_hideToggle->isToggled();
    m_pointsHidden = hidden;
    if (auto* pl = m_pointsLayer.get()) {
        pl->setPointsHidden(hidden, 0.15f);
    }
}

void GradientLayer::onRGBInputChanged() {
    if (!m_rInput || !m_gInput || !m_bInput || !m_picker || !m_colorSelector) return;
    TextInput* inputs[] = {m_rInput, m_gInput, m_bInput};
    int rgb[3];
    for (int i = 0; i < 3; i++) rgb[i] = numFromString<int>(inputs[i]->getString()).unwrapOr(0);

    if (rgb[0] > 255 || rgb[0] < 0) return m_rInput->setString(std::to_string(m_picker->getColor().r).c_str());
    if (rgb[1] > 255 || rgb[1] < 0) return m_gInput->setString(std::to_string(m_picker->getColor().g).c_str());
    if (rgb[2] > 255 || rgb[2] < 0) return m_bInput->setString(std::to_string(m_picker->getColor().b).c_str());

    m_ignoreColorChange = true;

    ccColor3B color = ccc3(rgb[0], rgb[1], rgb[2]);

    m_picker->setColor(color); m_colorSelector->setColor(color, 0.15f);

    m_ignoreColorChange = false;
}

void GradientLayer::colorValueChanged(ccColor3B color) {
    if (!m_ignoreColorChange) {
        setRGBInputs(color);

        m_colorSelector->getMainSprite()->setColor(color);
    }

    if (auto* pl = m_pointsLayer.get()) {
        if (ColorNode* point = pl->getSelectedPoint()) {
            point->setColor(color);
        }
    }

    save();
    updateGradient(false, false, false, true);
}

void GradientLayer::keyDown(enumKeyCodes key, double timestamp) {
    if (key == enumKeyCodes::KEY_Escape) {
        return onClose(nullptr);
    }

    if (Mod::get()->getSettingValue<bool>(kSettingDisableKeys)) return;

    if (key == enumKeyCodes::KEY_Backspace) {
        return onRemovePoint(nullptr);
    }

    if (key == enumKeyCodes::KEY_Enter) {
        return onAddPoint(nullptr);
    }

    if (key == enumKeyCodes::KEY_One) {
        return onColorToggle(m_mainColorToggle);
    }

    if (key == enumKeyCodes::KEY_Two) {
        return onColorToggle(m_secondaryColorToggle);
    }

    if (key == enumKeyCodes::KEY_Three) {
        return onColorToggle(m_glowColorToggle);
    }

    if (key == enumKeyCodes::KEY_Four) {
        return onColorToggle(m_lineColorToggle);
    }

    if (key == cocos2d::enumKeyCodes::KEY_Five) {
        return onColorToggle(m_whiteColorToggle);
    }

    if (key == enumKeyCodes::KEY_C) {
        return onCopy(nullptr);
    }

    if (key == enumKeyCodes::KEY_V) {
        return onPaste(nullptr);
    }

    if (key == enumKeyCodes::KEY_S) {
        return onSave(nullptr);
    }

    if (key == enumKeyCodes::KEY_O) {
        return onLoad(nullptr);
    }

    if (key == enumKeyCodes::KEY_L) {
        Loader::get()->queueInMainThread([self = Ref(this)] {
            if (!self || !self->getParent() || !self->m_dotToggle) return;
            self->m_dotToggle->toggle(!self->m_dotToggle->isToggled());
        });

        return onLockToggle(nullptr);
    }

    CCPoint move = {0, 0};
    float amount = paimon::settings::internal::safeSetting<float>(kSettingMoveStep, 1.0f);

    switch (key) {
        case enumKeyCodes::KEY_Up: move.setPoint(0, amount); break;
        case enumKeyCodes::KEY_Down: move.setPoint(0, -amount); break;
        case enumKeyCodes::KEY_Right: move.setPoint(amount, 0); break;
        case enumKeyCodes::KEY_Left: move.setPoint(-amount, 0); break;
        default: return;
    }

    if (auto* pl = m_pointsLayer.get()) {
        pl->moveSelected(move);
    }

    return FLAlertLayer::keyDown(key, timestamp);
}

bool GradientLayer::scrollWheel(float y, float x) {
    if (m_buttons.empty() || Mod::get()->getSettingValue<bool>(kSettingDisableKeys)) return false;

    auto& smooth = paimon::smoothscroll::SmoothScrollController::get();
    if (smooth.isReplaying()) {
        m_scroll += smooth.filteredWheelSteps(y, x);
        if (std::abs(m_scroll) < 0.999f) return true;
    } else {
        m_scroll = m_smoothScroll ? m_scroll + y : y;
        // one wheel notch is worth one step, whatever the platform reports per notch.
        float const oneStep = static_cast<float>(paimon::smoothscroll::kInputUnitsPerStep);
        if (m_scroll < oneStep && m_scroll > -oneStep && m_smoothScroll) return true;
    }

    int index = 0;

    for (IconButton* button : m_buttons) {
        if (button == m_selectedButton) {
            break;
        }

        index++;
    }

    float const direction = m_scroll > 0.f ? 1.f : -1.f;
    index += direction > 0.f ? 1 : -1;

    if (smooth.isReplaying()) {
        m_scroll -= direction;
        if (std::abs(m_scroll) < 0.001f) m_scroll = 0.f;
    } else {
        m_scroll = 0.f;
    }

    int count = static_cast<int>(m_buttons.size());
    if (index >= count) index = 0;
    if (index < 0) index = count - 1;

    onIconButton(m_buttons[index]);
    return true;
}

bool GradientLayer::init() {
    if (!PaimonPopup::init(440, 300)) return false;

    Dispatch<CCNode*, CCRect>("timestepyt.gdneko/create-neko-rect").send(
        m_mainLayer, {264.f, 75.f, 314.f, 96.f}
    );

    setMouseEnabled(true);

    m_smoothScroll = Loader::get()->isModLoaded("prevter.smooth-scroll");

    if (sdiEnabled()) {
        m_isSecondPlayer = sdiSaved<bool>("2pselected", false) && GradientCache::is2PSeparate();
    }

    auto* director = CCDirector::get();
    CCScene* scene = director ? director->getRunningScene() : nullptr;

    if (GJGarageLayer* garage = paimon::safeGetChildByType<GJGarageLayer>(scene, 0)) {
        m_garage.reset(static_cast<GradientGarageLayer*>(garage));
    }

    setTitle("Icon Gradients", "goldFont.fnt", 0.66f, 18.f);

    addInfoButton("Icon Gradients",
        "Build a gradient from <cy>color points</c> on the preview. <cg>Add</c> and "
        "<cr>Delete</c> points, drag them to move, and set each point's color with the "
        "picker or <cy>R/G/B</c> fields. Toggle <cy>Linear</c> or <cy>Radial</c>, lock the "
        "layout, and hide the dots. <cg>Save</c>/<co>Load</c> your gradients, and the gear "
        "opens animations.");

    auto addPanel = [this](CCPoint position, CCSize size, char const* id) {
        auto panel = CCScale9Sprite::create("square02b_001.png");
        panel->setContentSize(size);
        panel->setColor({0, 0, 0});
        panel->setOpacity(72);
        panel->setPosition(position);
        panel->setID(id);
        m_mainLayer->addChild(panel);
        return panel;
    };

    auto addCaption = [this](char const* text, CCPoint position, float scale = 0.34f) {
        return makeGradientLabel(m_mainLayer, text, position, scale, "goldFont.fnt");
    };

    auto const previewSize = CCSize{180.f, 134.f};
    auto const previewCenter = CCPoint{190.f, 193.f};
    auto const previewOrigin = CCPoint{100.f, 126.f};

    addPanel({52.f, 193.f}, {84.f, 134.f}, "icon-sidebar"_spr);
    addPanel(previewCenter, previewSize, "gradient-preview-panel"_spr);
    addPanel({358.f, 193.f}, {144.f, 134.f}, "color-editor-panel"_spr);
    addPanel({220.f, 84.f}, {420.f, 68.f}, "gradient-controls-panel"_spr);
    addPanel({220.f, 29.f}, {420.f, 34.f}, "gradient-actions-panel"_spr);

    addCaption("ICONS", {52.f, 250.f});
    addCaption("PREVIEW", {190.f, 250.f});
    m_playerCaption = addCaption("PLAYER", {46.f, 108.f}, 0.27f);
    m_playerCaption->setVisible(GradientCache::is2PSeparate());
    addCaption("MODE", {158.f, 108.f}, 0.3f);
    addCaption("CHANNEL", {326.f, 108.f}, 0.3f);

    auto settingsSprite = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
    settingsSprite->setScale(0.42f);

    auto settingsButton = CCMenuItemSpriteExtra::create(
        settingsSprite, this, menu_selector(GradientLayer::onAnimations)
    );
    settingsButton->setPosition({394.f, 282.f});
    settingsButton->setID("animation-button"_spr);
    m_buttonMenu->addChild(settingsButton);

    // these set the selected point's fill, so they sit on the color panel.
    auto addPointMode = [this](char const* title, float x, paimon::ui::Btn skin,
                               SEL_MenuHandler callback, char const* id) {
        auto sprite = paimon::ui::makeButtonSprite(title, skin, 54.f, 0.5f, "bigFont.fnt");
        auto button = CCMenuItemSpriteExtra::create(sprite, this, callback);
        button->setPosition({x, 250.f});
        button->setID(id);
        m_buttonMenu->addChild(button);
        return button;
    };
    paimon::ui::matchButtonLabels({
        addPointMode("Color", 329.f, paimon::ui::Btn::Gray,
            menu_selector(GradientLayer::onPointColor), "point-color-button"_spr),
        addPointMode("Image", 387.f, paimon::ui::Btn::Cyan,
            menu_selector(GradientLayer::onImage), "point-image-button"_spr),
    });

    for (size_t i = 0; i < 9; ++i) {
        IconType type = static_cast<IconType>(i);

        IconButton* btn = IconButton::create(
            this, menu_selector(GradientLayer::onIconButton), type, m_isSecondPlayer
        );

        btn->setScale(0.78f);

        m_buttons.push_back(btn);

        float column = static_cast<float>(i % 3);
        float row = static_cast<float>(i / 3);
        btn->setPosition({27.f + 25.f * column, 222.f - 30.f * row});

        m_buttonMenu->addChild(btn);
    }

    m_selectedButton = m_buttons.front();

    auto* pointsLayer = PointsLayer::create(previewSize, this, previewSize / 2.f);
    pointsLayer->setPosition(previewOrigin);
    pointsLayer->setID("gradient-points-layer"_spr);
    m_mainLayer->addChild(pointsLayer, 100);
    m_pointsLayer.reset(pointsLayer);

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!self || !self->getParent()) return;
        auto points = self->m_pointsLayer.lock();
        if (!points) return;
        if (CCTouchHandler* handler = CCTouchDispatcher::get()->findHandler(points.data())) {
            CCTouchDispatcher::get()->setPriority(-1000, handler->getDelegate());
        }
    });

    m_picker = ColorPicker::create();
    m_picker->setScale(0.46f);
    m_picker->setPosition({358.f, 208.f});
    m_picker->setDelegate(this);
    m_picker->setID("color-picker"_spr);

    m_mainLayer->addChild(m_picker);

    auto addRGBInput = [this](char const* name, float x, TextInput*& input) {
        auto label = CCLabelBMFont::create(name, "bigFont.fnt");
        label->setOpacity(150);
        label->setScale(0.32f);
        label->setPosition({x, 166.f});
        m_mainLayer->addChild(label);

        input = TextInput::create(47.f, name);
        if (!input) return;
        input->setScale(0.52f);
        input->setPosition({x, 145.f});
        input->setString("255");
        input->setCommonFilter(CommonFilter::Uint);
        input->setCallback([this](std::string const&) {
            this->onRGBInputChanged();
        });
        m_mainLayer->addChild(input);
    };

    addRGBInput("R", 312.f, m_rInput);
    addRGBInput("G", 344.f, m_gInput);
    addRGBInput("B", 376.f, m_bInput);

    // grouped by what they touch: points, clipboard, library.
    static constexpr float kActionW = 58.f;
    static constexpr float kActionGap = 4.f;
    static constexpr float kGroupGap = 14.f;
    static constexpr float kActionsY = 29.f;
    float const actionsW = kActionW * 6.f + kActionGap * 3.f + kGroupGap * 2.f;
    float actionX = 220.f - actionsW / 2.f;

    auto addActionButton = [this, &actionX](
        char const* text, paimon::ui::Btn skin, bool groupEnd,
        SEL_MenuHandler callback, char const* id
    ) {
        auto sprite = paimon::ui::makeButtonSprite(text, skin, kActionW, 0.55f, "bigFont.fnt");
        sprite->setCascadeOpacityEnabled(true);

        auto button = CCMenuItemSpriteExtra::create(sprite, this, callback);
        button->setCascadeOpacityEnabled(true);
        button->setID(id);
        button->setPosition({actionX + kActionW / 2.f, kActionsY});
        m_buttonMenu->addChild(button);
        actionX += kActionW + (groupEnd ? kGroupGap : kActionGap);
        return button;
    };

    m_addButton = addActionButton(
        "Add", paimon::ui::Btn::Green, false,
        menu_selector(GradientLayer::onAddPoint), "add-point-button"_spr
    );
    m_removeButton = addActionButton(
        "Delete", paimon::ui::Btn::Red, true,
        menu_selector(GradientLayer::onRemovePoint), "remove-point-button"_spr
    );
    m_copyButton = addActionButton(
        "Copy", paimon::ui::Btn::Gray, false,
        menu_selector(GradientLayer::onCopy), "copy-gradient-button"_spr
    );
    m_pasteButton = addActionButton(
        "Paste", paimon::ui::Btn::Gray, true,
        menu_selector(GradientLayer::onPaste), "paste-gradient-button"_spr
    );
    m_saveButton = addActionButton(
        "Save", paimon::ui::Btn::Green, false,
        menu_selector(GradientLayer::onSave), "save-gradient-button"_spr
    );
    m_loadButton = addActionButton(
        "Load", paimon::ui::Btn::Cyan, false,
        menu_selector(GradientLayer::onLoad), "load-gradient-button"_spr
    );
    paimon::ui::matchButtonLabels({m_addButton, m_removeButton, m_copyButton,
        m_pasteButton, m_saveButton, m_loadButton});

    m_hideToggle = CCMenuItemToggler::create(
        CCSprite::createWithSpriteFrameName("GJ_checkOff_001.png"),
        CCSprite::createWithSpriteFrameName("GJ_checkOn_001.png"),
        this,
        menu_selector(GradientLayer::onHideToggle)
    );
    m_hideToggle->setPosition({211.f, 84.f});
    m_hideToggle->setScale(0.44f);
    m_hideToggle->setCascadeOpacityEnabled(true);
    m_hideToggle->setID("hide-points-toggle"_spr);

    m_buttonMenu->addChild(m_hideToggle);

    m_playerToggle = PlayerToggle::create(this);
    m_playerToggle->setPosition({46.f, 84.f});
    m_playerToggle->setVisible(GradientCache::is2PSeparate());
    m_playerToggle->toggle(m_isSecondPlayer);
    m_playerToggle->setID("player-toggle"_spr);

    m_buttonMenu->addChild(m_playerToggle);
    m_linearToggle = GradientUtils::createTypeToggle(
        false, {106.f, 84.f}, this, menu_selector(GradientLayer::onTypeToggle)
    );
    m_linearToggle->setID("linear-gradient-toggle"_spr);
    m_buttonMenu->addChild(m_linearToggle);

    m_radialToggle = GradientUtils::createTypeToggle(
        true, {149.f, 84.f}, this, menu_selector(GradientLayer::onTypeToggle)
    );
    m_radialToggle->setID("radial-gradient-toggle"_spr);
    m_buttonMenu->addChild(m_radialToggle);

    addCaption("LINEAR", {106.f, 64.f}, 0.22f);
    addCaption("RADIAL", {149.f, 64.f}, 0.22f);
    addCaption("LOCK", {187.f, 64.f}, 0.22f);
    addCaption("HIDE", {211.f, 64.f}, 0.22f);

    m_countLabel = CCLabelBMFont::create("0 / 24", "chatFont.fnt");
    m_countLabel->setOpacity(170);
    m_countLabel->setScale(0.38f);
    m_countLabel->setAnchorPoint({1.f, 0.5f});
    m_countLabel->setPosition({276.f, 250.f});

    m_mainLayer->addChild(m_countLabel);

    auto lockOpen = CCSprite::createWithSpriteFrameName("GJ_lock_open_001.png");
    auto lockShut = CCSprite::createWithSpriteFrameName("GJ_lock_001.png");
    m_dotToggle = CCMenuItemToggler::create(lockOpen, lockShut, this, menu_selector(GradientLayer::onLockToggle));

    m_dotToggle->setScale(0.48f);
    m_dotToggle->setPosition({187.f, 84.f});
    m_dotToggle->setID("per-icon-toggle"_spr);

    m_buttonMenu->addChild(m_dotToggle);

    m_mainColorToggle = ColorToggle::create(this, menu_selector(GradientLayer::onColorToggle), ColorType::Main, this);
    m_mainColorToggle->setPosition({248.f, 84.f});

    m_buttonMenu->addChild(m_mainColorToggle);

    m_secondaryColorToggle = ColorToggle::create(this, menu_selector(GradientLayer::onColorToggle), ColorType::Secondary, this);
    m_secondaryColorToggle->setPosition({287.f, 84.f});

    m_buttonMenu->addChild(m_secondaryColorToggle);

    m_glowColorToggle = ColorToggle::create(this, menu_selector(GradientLayer::onColorToggle), ColorType::Glow, this);
    m_glowColorToggle->setPosition({326.f, 84.f});

    m_buttonMenu->addChild(m_glowColorToggle);

    m_whiteColorToggle = ColorToggle::create(this, menu_selector(GradientLayer::onColorToggle), ColorType::White, this);
    m_whiteColorToggle->setPosition({404.f, 84.f});

    m_buttonMenu->addChild(m_whiteColorToggle);

    m_lineColorToggle = ColorToggle::create(this, menu_selector(GradientLayer::onColorToggle), ColorType::Line, this);
    m_lineColorToggle->setPosition({365.f, 84.f});

    m_buttonMenu->addChild(m_lineColorToggle);

    // first paint from the per-channel defaults.
    std::pair<ColorToggle*, GradientConfig> defaults[] = {
        {m_mainColorToggle, GradientUtils::getDefaultConfig(ColorType::Main, m_isSecondPlayer)},
        {m_secondaryColorToggle, GradientUtils::getDefaultConfig(ColorType::Secondary, m_isSecondPlayer)},
        {m_glowColorToggle, GradientUtils::getDefaultConfig(ColorType::Glow, m_isSecondPlayer)},
        {m_whiteColorToggle, GradientUtils::getDefaultConfig(ColorType::White, m_isSecondPlayer)},
        {m_lineColorToggle, GradientUtils::getDefaultConfig(ColorType::Line, m_isSecondPlayer)},
    };

    for (auto& [toggle, cfg] : defaults) toggle->applyGradient(std::move(cfg), true, false);

    m_colorSelector = ColorToggle::create(
        this, menu_selector(GradientLayer::onColorSelector), ColorType::Main, this, false
    );
    m_colorSelector->setPosition({408.f, 145.f});
    m_colorSelector->setID("selected-color-button"_spr);

    m_buttonMenu->addChild(m_colorSelector);
    addCaption("PICK", {408.f, 166.f}, 0.25f);

    for (IconButton* button : m_buttons) {
        button->setLocked(
            Mod::get()->hasSavedValue(GradientUtils::getConfigKey(button->getType(), m_isSecondPlayer)),
            true
        );
    }

    m_mainColorToggle->setSelected(true);

    load(IconType::Cube, ColorType::Main, true, true);

    IconType last = GradientCache::getLastSelected();

    if (last != IconType::Cube) {
        Loader::get()->queueInMainThread([self = Ref(this), last] {
            if (!self || !self->getParent()) return;
            for (IconButton* button : self->m_buttons)
                if (button->getType() == last) { self->onIconButton(button); }
        });
    }

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!self || !self->getParent()) return;
        if (auto points = self->m_pointsLayer.lock()) points->selectLast();
    });

    updateGlowToggle();

    // the points layer must win touch priority over the garage below.
    auto dispatcher = CCTouchDispatcher::get();
    runAction(CCSequence::create(
        CCDelayTime::create(0.1f),
        CallFuncExt::create([this, dispatcher] {
            if (!getParent()) return;
            auto points = m_pointsLayer.lock();
            if (!points) return;
            if (CCTouchHandler* handler = dispatcher->findHandler(points.data()))
                dispatcher->setPriority(-1001, handler->getDelegate());
        }),
        nullptr
    ));

    return true;
}
