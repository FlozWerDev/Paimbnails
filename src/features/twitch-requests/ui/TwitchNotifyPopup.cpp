#include "TwitchNotifyPopup.hpp"

#include "../TwitchRequestManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/ScissorClipNode.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <fmt/format.h>

#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;

namespace kit = paimon::configkit;
namespace ui = paimon::ui;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr float kPopupWidth = 420.f;
constexpr float kPopupHeight = 300.f;
constexpr float kStripHeight = 90.f;
constexpr ccColor3B kAccent = {145, 90, 255};
constexpr ccColor3B kInfoColor = {171, 197, 232};

int childTouchPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

std::string optionName(std::vector<std::string> const& names, int index) {
    if (index < 0 || index >= static_cast<int>(names.size())) return {};
    return names[static_cast<size_t>(index)];
}

CCNode* makeFakeScreen(CCSize size) {
    if (auto* bg = paimon::SpriteHelper::safeCreate("GJ_gradientBG.png")) {
        bg->setAnchorPoint({0.f, 0.f});
        bg->setScaleX(size.width / std::max(bg->getContentSize().width, 1.f));
        bg->setScaleY(size.height / std::max(bg->getContentSize().height, 1.f));
        bg->setColor({44, 28, 84});
        return bg;
    }
    auto* flat = paimon::SpriteHelper::createColorPanel(
        size.width, size.height, {28, 20, 56}, 255, 4.f);
    if (flat) flat->setAnchorPoint({0.f, 0.f});
    return flat;
}

CCLabelBMFont* makeInfoLine() {
    auto* label = CCLabelBMFont::create("", "chatFont.fnt");
    label->setAnchorPoint({0.f, 0.5f});
    label->setColor(kInfoColor);
    label->setScale(0.42f);
    return label;
}

} // namespace

TwitchNotifyPopup* TwitchNotifyPopup::create() {
    auto* ret = new TwitchNotifyPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool TwitchNotifyPopup::init() {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    setTitle(tx("Avisos en juego", "In-Game Alerts"));
    addCorners();
    addInfoButton(tx("Avisos en juego", "In-Game Alerts"),
        tx("Muestra una tarjeta flotante dentro de Geometry Dash cuando llega un pedido.\n\n"
        "La <cy>vista previa</c> imita tu pantalla real: esquina, tamaño y duracion. "
        "<cg>Probar aviso</c> lanza una tarjeta de ejemplo encima del juego.\n\n"
        "Esto es independiente de los avisos visuales dentro de OBS.",
        "Shows a floating card inside Geometry Dash when a request arrives.\n\n"
        "The <cy>preview</c> mirrors your real screen: corner, size, and duration. "
        "<cg>Test alert</c> spawns a sample card over the game.\n\n"
        "This is separate from visual alerts inside OBS."));
    paimon::markDynamicPopup(this);

    m_config = notifyConfig();

    auto const content = m_mainLayer->getContentSize();
    float const width = content.width - 24.f;
    float const stripY = content.height - 42.f - kStripHeight;

    buildPreview({12.f, stripY}, {width, kStripHeight});
    buildOptions({12.f, 8.f}, {width, stripY - 14.f});

    rebuildCard(false);
    scheduleUpdate();
    return true;
}

void TwitchNotifyPopup::buildPreview(CCPoint origin, CCSize size) {
    auto* panel = CCNode::create();
    panel->setContentSize(size);
    panel->setPosition(origin);
    m_mainLayer->addChild(panel);

    if (auto* bg = ui::makeInset(size, kit::kCardAlpha)) {
        panel->addChild(bg, -1);
    }

    auto const win = CCDirector::get()->getWinSize();
    float const aspect = win.width / std::max(win.height, 1.f);
    float screenHeight = size.height - 12.f;
    float screenWidth = screenHeight * aspect;
    // Clamp width on ultrawide monitors so right-hand controls always fit comfortably.
    float const maxScreenW = std::max(80.f, size.width - 142.f);
    if (screenWidth > maxScreenW) {
        screenWidth = maxScreenW;
        screenHeight = screenWidth / std::max(aspect, 0.5f);
    }
    m_ratio = screenWidth / std::max(win.width, 1.f);

    float const screenY = (size.height - screenHeight) * 0.5f;
    CCNode* screen = paimon::ScissorClipNode::create(
        paimon::SpriteHelper::createRectStencil(screenWidth, screenHeight));
    if (!screen) screen = CCNode::create();
    screen->setContentSize({screenWidth, screenHeight});
    screen->setPosition({6.f, screenY});
    panel->addChild(screen);
    m_screen = screen;

    if (auto* fake = makeFakeScreen({screenWidth, screenHeight})) {
        fake->setPosition({0.f, 0.f});
        screen->addChild(fake, -1);
    }

    if (auto* frame = paimon::SpriteHelper::createRoundedRectOutline(
            screenWidth, screenHeight, 3.f, ccc4FFromccc3B({120, 140, 190}), 1.f)) {
        frame->setPosition({6.f, screenY});
        panel->addChild(frame, 3);
    }

    float const textLeft = screenWidth + 16.f;
    float const textWidth = std::max(60.f, size.width - textLeft - 10.f);

    auto* caption = CCLabelBMFont::create(tx("Vista previa", "Preview"), "bigFont.fnt");
    caption->setAnchorPoint({0.f, 0.5f});
    caption->setScale(0.42f);
    caption->setPosition({textLeft, size.height - 12.f});
    panel->addChild(caption);

    m_infoWidth = textWidth;

    float y = size.height - 27.f;
    auto addInfo = [&](CCLabelBMFont*& slot) {
        slot = makeInfoLine();
        slot->setPosition({textLeft, y});
        panel->addChild(slot);
        y -= 13.f;
    };
    addInfo(m_spotLabel);
    addInfo(m_sizeLabel);
    addInfo(m_animLabel);

    auto* menu = ui::makeZeroMenu("notify-preview-menu");
    menu->setTouchPriority(childTouchPrio());
    panel->addChild(menu, 5);

    if (auto* button = ui::makeButton(tx("Probar aviso", "Test alert"), [this] { this->onTest(); },
            ui::Btn::Green, std::min(textWidth, 160.f), 0.58f)) {
        button->setPosition({textLeft + textWidth / 2.f, 16.f});
        menu->addChild(button);
    }
}

void TwitchNotifyPopup::buildOptions(CCPoint origin, CCSize size) {
    float const innerW = kit::cardInnerWidth(size.width);

    std::vector<CCNode*> items;

    items.push_back(kit::makeCard(size.width, tx("Aviso de request nuevo", "New Request Alert"), kAccent, {
        kit::makeHeroToggle(
            innerW,
            tx("Avisar en pantalla", "Show on screen"),
            tx("Cuando tu chat pide un nivel, estes donde estes.", "When your chat requests a level, wherever you are."),
            m_config.enabled,
            [this](bool value) {
                this->apply([value](NotifyConfig& config) { config.enabled = value; },
                    false, value);
            }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Tambien con esta lista abierta", "Also with this list open"), tx("Aqui la cola ya se ve sola.", "Here the queue is already visible."),
            m_config.overLayer,
            [this](bool value) {
                this->apply([value](NotifyConfig& config) { config.overLayer = value; },
                    false, false);
            }
        ),
    }));

    items.push_back(kit::makeCard(size.width, tx("Donde sale", "Position"), {115, 215, 255}, {
        kit::makeSelectRow(
            innerW,
            tx("Sitio", "Corner"), tx("Las nueve esquinas y lados de la pantalla.", "The nine corners and edges of the screen."),
            notifySpotNames(), static_cast<int>(m_config.spot),
            [this](int index) {
                this->apply([index](NotifyConfig& config) {
                    config.spot = static_cast<NotifySpot>(
                        std::clamp(index, 0, kNotifySpotCount - 1));
                }, false, true);
            }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Ajuste horizontal", "Horizontal offset"), tx("Mueve la tarjeta sin cambiar de esquina.", "Moves the card without changing corner."),
            m_config.offsetX, -kNotifyMaxOffsetX, kNotifyMaxOffsetX,
            [](double value) { return fmt::format("{:+.0f} px", value); },
            [this](double value) {
                this->apply([value](NotifyConfig& config) {
                    config.offsetX = static_cast<float>(value);
                }, false, false);
            }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Ajuste vertical", "Vertical offset"), "",
            m_config.offsetY, -kNotifyMaxOffsetY, kNotifyMaxOffsetY,
            [](double value) { return fmt::format("{:+.0f} px", value); },
            [this](double value) {
                this->apply([value](NotifyConfig& config) {
                    config.offsetY = static_cast<float>(value);
                }, false, false);
            }
        ),
    }));

    items.push_back(kit::makeCard(size.width, tx("Como se ve", "Appearance"), {255, 205, 61}, {
        kit::makeSliderRow(
            innerW,
            tx("Tamaño", "Size"), tx("Lo grande que sale la tarjeta.", "How large the card appears."),
            m_config.scale, kNotifyMinScale, kNotifyMaxScale,
            [](double value) { return fmt::format("{:.0f}%", value * 100.0); },
            [this](double value) {
                this->apply([value](NotifyConfig& config) {
                    config.scale = static_cast<float>(value);
                }, false, false);
            }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Segundos en pantalla", "Seconds on screen"), tx("Sin contar la entrada ni la salida.", "Excluding enter and exit animations."),
            m_config.seconds, kNotifyMinSeconds, kNotifyMaxSeconds,
            [](double value) { return fmt::format("{:.1f} s", value); },
            [this](double value) {
                this->apply([value](NotifyConfig& config) {
                    config.seconds = static_cast<float>(value);
                }, false, false);
            }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Nombre del nivel", "Level name"), tx("Si todavia no se conoce, la tarjeta enseña la ID.", "If unknown yet, the card shows the ID."),
            m_config.showLevel,
            [this](bool value) {
                this->apply([value](NotifyConfig& config) { config.showLevel = value; },
                    true, true);
            }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Quien lo pidio", "Requester"), tx("El nick del chat, con el color de su plataforma.", "Chat username, tinted by platform."),
            m_config.showRequester,
            [this](bool value) {
                this->apply([value](NotifyConfig& config) { config.showRequester = value; },
                    true, true);
            }
        ),
    }));

    items.push_back(kit::makeCard(size.width, tx("Animacion y sonido", "Animation & Sound"), {120, 255, 140}, {
        kit::makeSelectRow(
            innerW,
            tx("Entrada", "Enter"), tx("Como aparece la tarjeta.", "How the card appears."),
            notifyEnterNames(), static_cast<int>(m_config.enter),
            [this](int index) {
                this->apply([index](NotifyConfig& config) {
                    config.enter = static_cast<NotifyEnter>(
                        std::clamp(index, 0, kNotifyEnterCount - 1));
                }, false, true);
            }
        ),
        kit::makeSelectRow(
            innerW,
            tx("Salida", "Exit"), tx("Como se va cuando se acaba el tiempo.", "How it leaves when time is up."),
            notifyExitNames(), static_cast<int>(m_config.exit),
            [this](int index) {
                this->apply([index](NotifyConfig& config) {
                    config.exit = static_cast<NotifyExit>(
                        std::clamp(index, 0, kNotifyExitCount - 1));
                }, false, false);
                this->replayExit();
            }
        ),
        kit::makeSelectRow(
            innerW,
            tx("Sonido", "Sound"), tx("Suena al aparecer, con el volumen de efectos del juego.", "Plays on appear, using the game's SFX volume."),
            notifySoundNames(), static_cast<int>(m_config.sound),
            [this](int index) {
                this->apply([index](NotifyConfig& config) {
                    config.sound = static_cast<NotifySound>(
                        std::clamp(index, 0, kNotifySoundCount - 1));
                }, false, false);
                playNotifySound(m_config);
            }
        ),
    }));

    m_scroll = kit::makeScrollStack(size, items);
    if (m_scroll) {
        m_scroll->setPosition(origin);
        m_mainLayer->addChild(m_scroll);
    }
}

void TwitchNotifyPopup::apply(
    std::function<void(NotifyConfig&)> const& change,
    bool rebuild,
    bool replay
) {
    change(m_config);
    setNotifyConfig(m_config);
    m_config = notifyConfig();

    if (rebuild) {
        rebuildCard(replay);
    } else {
        syncCard(replay);
    }
}

void TwitchNotifyPopup::rebuildCard(bool replayEnter) {
    if (!m_screen) return;

    if (m_card) {
        m_card->removeFromParent();
        m_card = nullptr;
    }

    m_card = buildNotifyCard(
        m_config,
        TwitchRequestManager::get().selected(),
        tx("Nivel de ejemplo", "Example level"), 12345, tx("tu_chat", "your_chat"));
    if (m_card) m_screen->addChild(m_card, 2);
    syncCard(replayEnter);
}

CCPoint TwitchNotifyPopup::cardRestPoint() const {
    if (!m_card) return {0.f, 0.f};
    return notifyRestPoint(m_config, m_card->getContentSize(), 0) * m_ratio;
}

void TwitchNotifyPopup::syncCard(bool replayEnter) {
    auto setInfo = [this](CCLabelBMFont* label, std::string text) {
        if (!label) return;
        label->setString(text.c_str());
        label->limitLabelWidth(m_infoWidth, 0.42f, 0.22f);
    };
    setInfo(m_spotLabel, fmt::format(fmt::runtime(tx("Sitio: {}", "Spot: {}")),
        optionName(notifySpotNames(), static_cast<int>(m_config.spot))));
    setInfo(m_sizeLabel, fmt::format(fmt::runtime(tx("Tamaño {:.0f}%  |  {:.1f}s", "Size {:.0f}%  |  {:.1f}s")),
        m_config.scale * 100.f, m_config.seconds));
    setInfo(m_animLabel, fmt::format("{} -> {}",
        optionName(notifyEnterNames(), static_cast<int>(m_config.enter)),
        optionName(notifyExitNames(), static_cast<int>(m_config.exit))));

    if (!m_card) return;

    m_card->stopAllActions();
    m_card->setScale(m_config.scale * m_ratio);
    m_card->setRotation(0.f);
    m_card->setOpacity(255);
    auto const rest = cardRestPoint();
    m_card->setPosition(rest);

    if (replayEnter) runNotifyEnter(m_card, m_config, rest);
}

void TwitchNotifyPopup::replayExit() {
    if (!m_card) return;

    // Reset scale back to the full target scale so repeated Exit clicks do not compound shrink.
    m_card->stopAllActions();
    m_card->setScale(m_config.scale * m_ratio);
    m_card->setRotation(0.f);
    m_card->setOpacity(255);

    Ref<TwitchNotifyPopup> self = this;
    runNotifyExit(m_card, m_config, cardRestPoint(), [self] {
        if (!self) return;
        Loader::get()->queueInMainThread([self] {
            if (self && self->getParent()) self->syncCard(true);
        });
    });
}

void TwitchNotifyPopup::onTest() {
    showNotifyDemo();
}

void TwitchNotifyPopup::update(float dt) {
    if (!kit::hasPopupAbove(this)) {
        kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    }
}

bool TwitchNotifyPopup::scrollWheel(float x, float y) {
    if (kit::hasPopupAbove(this)) return false;
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
    return PaimonPopup::scrollWheel(x, y);
}

} // namespace paimon::twitch
