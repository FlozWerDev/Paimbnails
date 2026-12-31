#include "TwitchChatConfigPopup.hpp"

#include "TwitchChatOverlay.hpp"
#include "../TwitchChatService.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/NineSlice.hpp>

#include <algorithm>
#include <array>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::twitch_chat {

namespace {

using paimon::loc::tx;
namespace ui = paimon::ui;

constexpr char const* kSavedOpacityKey = "twitch-chat-opacity";
constexpr std::array<float, 4> kOpacityPresets = {0.40f, 0.65f, 0.85f, 1.00f};
constexpr std::array<char const*, 4> kOpacityLabels = {"40%", "65%", "85%", "100%"};

CCMenuItemSpriteExtra* makeOpacityChip(char const* text, std::function<void()> cb) {
    auto* body = CCNode::create();
    body->setContentSize({44.f, 22.f});
    body->setAnchorPoint({0.5f, 0.5f});

    if (auto* bg = NineSlice::create("square02b_001.png")) {
        bg->setTag(10);
        bg->setScaleMultiplier(0.30f);
        bg->setContentSize({44.f, 22.f});
        bg->setColor({45, 36, 72});
        bg->setOpacity(225);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setPosition({0.f, 0.f});
        body->addChild(bg, 0);
    }

    if (auto* lbl = CCLabelBMFont::create(text, "bigFont.fnt")) {
        lbl->setTag(11);
        lbl->setScale(0.30f);
        lbl->setColor({235, 232, 245});
        lbl->setPosition({22.f, 11.5f});
        body->addChild(lbl, 1);
    }

    return CCMenuItemExt::createSpriteExtra(body, [cb = std::move(cb)](CCMenuItemSpriteExtra*) {
        if (cb) cb();
    });
}

} // namespace

TwitchChatConfigPopup* TwitchChatConfigPopup::create() {
    auto* ret = new TwitchChatConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void TwitchChatConfigPopup::open() {
    if (auto* popup = create()) {
        popup->show();
    }
}

TwitchChatConfigPopup::~TwitchChatConfigPopup() {
    ui::detachGeodeTextInputsRecursive(this);
}

bool TwitchChatConfigPopup::init() {
    constexpr float kW = 320.f;
    constexpr float kH = 266.f;
    if (!PaimonPopup::init(kW, kH)) return false;

    setTitle(tx("Configurar Chat de Twitch", "Twitch Chat Settings"));
    addCorners();
    paimon::markDynamicPopup(this);

    auto& service = TwitchChatService::get();
    if (auto* mod = Mod::get()) {
        m_opacity = static_cast<float>(std::clamp(
            mod->getSavedValue<double>(kSavedOpacityKey, 0.85), 0.30, 1.0));
    }

    auto* menu = ui::makeZeroMenu("twitch-chat-config-menu"_spr);
    menu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
    m_mainLayer->addChild(menu, 5);

    // Channel input
    auto* chTitle = ui::makeLabel(tx("Canal de Twitch", "Twitch Channel"), 260.f, 0.38f, {212, 168, 255});
    chTitle->setAnchorPoint({0.f, 0.5f});
    chTitle->setPosition({26.f, 214.f});
    m_mainLayer->addChild(chTitle);

    m_channelInput = TextInput::create(268.f, tx("usuario_twitch", "twitch_channel"), "chatFont.fnt");
    if (!m_channelInput) return false;
    ui::enableUnicodeTextInput(m_channelInput, CommonFilter::Text);
    m_channelInput->setMaxCharCount(64);
    m_channelInput->setString(service.resolvedChannel());
    m_channelInput->setPosition({kW * 0.5f, 190.f});
    WeakRef<TwitchChatConfigPopup> weak = this;
    m_channelInput->setEnterCallback([weak](std::string const&) {
        if (auto self = weak.lock()) {
            self->onSaveAndConnect();
        }
    });
    m_mainLayer->addChild(m_channelInput);

    // Filter toggles
    auto addToggleRow = [&](float y, char const* label, bool initial, std::function<void(bool)> onChange) {
        auto* lbl = ui::makeLabel(label, 218.f, 0.36f, ui::palette::text);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({28.f, y});
        m_mainLayer->addChild(lbl);

        if (auto* toggle = ui::makeToggle(initial, std::move(onChange), 0.65f)) {
            toggle->setPosition({kW - 42.f, y});
            menu->addChild(toggle);
        }
    };

    addToggleRow(152.f, tx("Mostrar quien se une", "Show viewer joins"), service.showJoins(), [](bool on) {
        TwitchChatService::get().setShowJoins(on);
    });
    addToggleRow(128.f, tx("Mostrar quien sale", "Show viewer leaves"), service.showParts(), [](bool on) {
        TwitchChatService::get().setShowParts(on);
    });
    addToggleRow(104.f, tx("Mostrar subs, raids y eventos", "Show subs, raids & events"), service.showEvents(), [](bool on) {
        TwitchChatService::get().setShowEvents(on);
    });

    // Opacity selector
    auto* opLabel = ui::makeLabel(tx("Opacidad", "Opacity"), 82.f, 0.36f, ui::palette::muted);
    opLabel->setAnchorPoint({0.f, 0.5f});
    opLabel->setPosition({28.f, 74.f});
    m_mainLayer->addChild(opLabel);

    float chipX = 114.f;
    for (size_t i = 0; i < kOpacityPresets.size(); ++i) {
        float const val = kOpacityPresets[i];
        auto* chip = makeOpacityChip(kOpacityLabels[i], [weak, val] {
            if (auto self = weak.lock()) {
                self->selectOpacity(val);
            }
        });
        chip->setPosition({chipX, 74.f});
        menu->addChild(chip);
        m_opacityBtns[i] = chip;
        chipX += 50.f;
    }
    updateOpacityButtons();

    // Bottom buttons
    if (auto* resetBtn = ui::makeButton(
            tx("Pos. Derecha", "Reset Right"),
            [] { TwitchChatOverlay::resetToRightSide(); },
            ui::Btn::Gray, 118.f, 0.62f)) {
        resetBtn->setPosition({92.f, 30.f});
        menu->addChild(resetBtn);
    }

    if (auto* connectBtn = ui::makeButton(
            tx("Conectar", "Connect"),
            [weak] {
                if (auto self = weak.lock()) {
                    self->onSaveAndConnect();
                }
            },
            ui::Btn::Green, 118.f, 0.62f)) {
        connectBtn->setPosition({kW - 92.f, 30.f});
        menu->addChild(connectBtn);
    }

    return true;
}

void TwitchChatConfigPopup::selectOpacity(float opacity) {
    m_opacity = std::clamp(opacity, 0.30f, 1.0f);
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<double>(kSavedOpacityKey, m_opacity);
        (void)mod->saveData();
    }
    updateOpacityButtons();
    TwitchChatOverlay::refreshAppearance();
}

void TwitchChatConfigPopup::updateOpacityButtons() {
    for (size_t i = 0; i < m_opacityBtns.size(); ++i) {
        auto* btn = m_opacityBtns[i];
        if (!btn) continue;
        auto* body = btn->getNormalImage();
        if (!body) continue;
        bool const active = std::fabs(m_opacity - kOpacityPresets[i]) < 0.06f;
        if (auto* bg = typeinfo_cast<NineSlice*>(body->getChildByTag(10))) {
            bg->setColor(active ? ccColor3B{145, 70, 255} : ccColor3B{45, 36, 72});
            bg->setOpacity(active ? 245 : 210);
        }
        if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(body->getChildByTag(11))) {
            lbl->setColor(active ? ccColor3B{255, 255, 255} : ccColor3B{195, 190, 215});
        }
    }
}

void TwitchChatConfigPopup::onSaveAndConnect() {
    std::string raw = m_channelInput ? m_channelInput->getString() : std::string{};
    std::string normalized = normalizeTwitchChannel(raw);
    if (!raw.empty() && normalized.empty()) {
        PaimonNotify::show(
            tx("Nombre de canal de Twitch invalido", "Invalid Twitch channel name"),
            NotificationIcon::Warning
        );
        return;
    }

    TwitchChatService::get().setChannel(normalized);
    TwitchChatOverlay::refreshAppearance();
    onClose(nullptr);
}

} // namespace paimon::twitch_chat
