#include "QuickButtonSfxPopup.hpp"

#include "QuickButtonEditKit.hpp"
#include "../services/QuickButtonSfx.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <algorithm>
#include <filesystem>

using namespace geode::prelude;

namespace paimon::quickhub {

using paimon::loc::tx;

QuickButtonSfxPopup* QuickButtonSfxPopup::create(
    CustomQuickButton* target, std::function<void()> onChanged) {
    if (!target) return nullptr;
    auto* ret = new QuickButtonSfxPopup();
    ret->m_target = target;
    ret->m_onChanged = std::move(onChanged);
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void QuickButtonSfxPopup::changed() {
    if (m_onChanged) m_onChanged();
    refresh();
}

void QuickButtonSfxPopup::syncInputs() {
    if (m_gameInput && m_gameInput->isVisible()) {
        m_target->sfxPath = std::string(m_gameInput->getString());
    }
    if (m_onlineInput && m_onlineInput->isVisible()) {
        m_target->sfxId = std::max(0, utils::numFromString<int>(
            std::string(m_onlineInput->getString())).unwrapOr(0));
    }
}

void QuickButtonSfxPopup::onExit() {
    syncInputs();
    if (m_onChanged) m_onChanged();
    Popup::onExit();
}

bool QuickButtonSfxPopup::init() {
    if (!PaimonPopup::init(400.f, 330.f)) return false;
    paimon::markDynamicPopup(this);
    this->setTitle(tx("Sonido del boton", "Button sound"));
    this->addCorners();
    this->addInfoButton(tx("Sonido del boton", "Button sound"),
        tx("Elige que suena al pulsar el boton rapido.\n\n"
           "<cy>No</c> usa el sonido original; <cj>Juego</c> un ogg del juego por nombre; "
           "<cj>Online</c> un ID de la libreria de SFX; <cj>Archivo</c> un mp3/ogg/wav/flac "
           "tuyo.\n\n"
           "Ajusta <co>volumen, velocidad, recorte y fundidos</c>, o usa un preajuste. "
           "<cg>Probar</c> reproduce el resultado.",
           "Choose what plays when pressing the quick button.\n\n"
           "<cy>None</c> uses the original sound; <cj>Game</c> plays a game ogg by name; "
           "<cj>Online</c> uses an SFX library ID; <cj>File</c> uses your own mp3/ogg/wav/flac.\n\n"
           "Adjust <co>volume, speed, trim, and fades</c>, or use a preset. "
           "<cg>Test</c> previews the result."));

    namespace ui = paimon::ui;
    auto size = m_mainLayer->getContentSize();
    float cx = size.width * 0.5f;

    m_menu = CCMenu::create();
    m_menu->setPosition({0.f, 0.f});
    m_menu->setContentSize(size);
    m_mainLayer->addChild(m_menu, 3);

    if (auto* inset = ui::makeInset({size.width - 28.f, 70.f}, 110)) {
        inset->setPosition({14.f, 220.f});
        m_mainLayer->addChild(inset, 0);
    }

    m_ctx = CCNode::create();
    m_ctx->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_ctx, 2);

    struct Src { char const* es; char const* en; QuickButtonSfxKind kind; };
    static const Src sources[] = {
        {"No",      "None",   QuickButtonSfxKind::None},
        {"Juego",   "Game",   QuickButtonSfxKind::Game},
        {"Online",  "Online", QuickButtonSfxKind::Online},
        {"Archivo", "File",   QuickButtonSfxKind::File},
    };
    float sx = cx - 141.f;
    for (auto const& src : sources) {
        bool selected = static_cast<QuickButtonSfxKind>(m_target->sfxKind) == src.kind;
        auto kind = src.kind;
        auto* item = makeMiniButton(tx(src.es, src.en), selected, [this, kind] {
            syncInputs();
            m_target->sfxKind = static_cast<int>(kind);
            changed();
        });
        item->setPosition({sx + 47.f, 282.f});
        m_menu->addChild(item);
        sx += 94.f;
    }

    auto addValue = [&](CCLabelBMFont*& slot, float x, float y) {
        slot = CCLabelBMFont::create("", "chatFont.fnt");
        slot->setScale(0.5f);
        slot->setPosition({x, y});
        m_mainLayer->addChild(slot, 2);
    };
    auto addCap = [&](char const* text, float x, float y) {
        auto* label = CCLabelBMFont::create(text, "goldFont.fnt");
        label->setScale(0.32f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({x, y});
        m_mainLayer->addChild(label, 2);
    };
    auto addStepper = [&](float y, float cxb, std::function<void(int)> step) {
        auto* minus = makeMiniButton("-", false, [step] { step(-1); });
        minus->setPosition({cxb - 62.f, y});
        m_menu->addChild(minus);
        auto* plus = makeMiniButton("+", false, [step] { step(1); });
        plus->setPosition({cxb + 62.f, y});
        m_menu->addChild(plus);
    };

    addCap(tx("Volumen", "Volume"), 24.f, 168.f);
    addValue(m_volValue, cx + 40.f, 168.f);
    addStepper(168.f, cx + 40.f, [this](int d) {
        m_target->sfxVolume = std::clamp(m_target->sfxVolume + d * 0.05f, 0.f, 1.f);
        changed();
    });

    addCap(tx("Velocidad", "Speed"), 24.f, 146.f);
    addValue(m_speedValue, cx + 40.f, 146.f);
    addStepper(146.f, cx + 40.f, [this](int d) {
        m_target->sfxSpeed = std::clamp(m_target->sfxSpeed + d * 0.05f, 0.4f, 2.5f);
        changed();
    });

    auto addPreset = [&](char const* label, float x, float vol, float speed, int fi, int fo) {
        auto* item = makeMiniButton(label, false, [this, vol, speed, fi, fo] {
            m_target->sfxVolume = vol;
            m_target->sfxSpeed = speed;
            m_target->sfxFadeInMs = fi;
            m_target->sfxFadeOutMs = fo;
            changed();
        });
        item->setPosition({x, 124.f});
        m_menu->addChild(item);
    };
    addPreset(tx("Suave", "Soft"), cx - 80.f, 0.6f, 0.9f, 150, 200);
    addPreset("Normal", cx, 1.f, 1.f, 0, 0);
    addPreset(tx("Impacto", "Punch"), cx + 80.f, 1.f, 1.25f, 0, 0);

    addCap(tx("Inicio", "Start"), 24.f, 102.f);
    addValue(m_startValue, cx - 40.f, 102.f);
    addStepper(102.f, cx - 40.f, [this](int d) {
        m_target->sfxStartMs = std::max(0, m_target->sfxStartMs + d * 100);
        changed();
    });

    addCap(tx("Fin (0=todo)", "End (0=full)"), 200.f, 102.f);
    addValue(m_endValue, cx + 116.f, 102.f);
    addStepper(102.f, cx + 116.f, [this](int d) {
        m_target->sfxEndMs = std::max(0, m_target->sfxEndMs + d * 100);
        changed();
    });

    addCap(tx("Fundido in/out", "Fade in/out"), 24.f, 80.f);
    addValue(m_fadeValue, cx - 40.f, 80.f);
    {
        auto* minus = makeMiniButton("-", false, [this] {
            m_target->sfxFadeInMs = std::max(0, m_target->sfxFadeInMs - 50);
            m_target->sfxFadeOutMs = std::max(0, m_target->sfxFadeOutMs - 50);
            changed();
        });
        minus->setPosition({cx - 102.f, 80.f});
        m_menu->addChild(minus);
        auto* plus = makeMiniButton("+", false, [this] {
            m_target->sfxFadeInMs = std::min(2000, m_target->sfxFadeInMs + 50);
            m_target->sfxFadeOutMs = std::min(2000, m_target->sfxFadeOutMs + 50);
            changed();
        });
        plus->setPosition({cx + 22.f, 80.f});
        m_menu->addChild(plus);
    }

    m_durLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_durLabel->setScale(0.42f);
    m_durLabel->setPosition({cx, 60.f});
    m_mainLayer->addChild(m_durLabel, 2);

    auto* testBtn = ui::makeButton(tx("Probar", "Test"), [this] {
        syncInputs();
        if (!playQuickButtonSfx(*m_target)) {
            PaimonNotify::show(tx("Sin sonido: elige o descarga primero.", "No sound: choose or download first."), NotificationIcon::Warning);
        }
        refresh();
    }, ui::Btn::Cyan, 0.f, 0.55f, "bigFont.fnt");
    testBtn->setPosition({cx - 70.f, 32.f});
    m_menu->addChild(testBtn);

    auto* doneBtn = ui::makeButton(tx("Listo", "Done"), [this] {
        syncInputs();
        this->keyBackClicked();
    }, ui::Btn::Green, 0.f, 0.6f);
    doneBtn->setPosition({cx + 70.f, 32.f});
    m_menu->addChild(doneBtn);

    refresh();
    return true;
}

void QuickButtonSfxPopup::refresh() {
    if (!m_ctx) return;
    m_ctx->removeAllChildren();
    m_gameInput = nullptr;
    m_onlineInput = nullptr;
    m_fileLabel = nullptr;
    // own menu for context buttons (online/file): clearing m_ctx drops it with no count pruning.
    m_dynMenu = CCMenu::create();
    m_dynMenu->setPosition({0.f, 0.f});
    m_dynMenu->setContentSize(m_mainLayer->getContentSize());
    m_ctx->addChild(m_dynMenu, 3);

    auto size = m_mainLayer->getContentSize();
    float cx = size.width * 0.5f;
    auto kind = static_cast<QuickButtonSfxKind>(m_target->sfxKind);

    if (kind == QuickButtonSfxKind::None) {
        auto* hint = CCLabelBMFont::create(tx("Suena el sonido original del juego.", "Plays the original game sound."), "chatFont.fnt");
        hint->setScale(0.45f);
        hint->setPosition({cx, 236.f});
        m_ctx->addChild(hint);
    } else if (kind == QuickButtonSfxKind::Game) {
        m_gameInput = TextInput::create(240.f / 0.8f, "explode_11.ogg", "chatFont.fnt");
        if (m_gameInput) {
            m_gameInput->setCommonFilter(CommonFilter::Text);
            m_gameInput->setMaxCharCount(64);
            m_gameInput->setString(m_target->sfxPath);
            m_gameInput->setScale(0.8f);
            m_gameInput->setPosition({cx, 244.f});
            m_ctx->addChild(m_gameInput);
        }
        auto* hint = CCLabelBMFont::create(tx("Nombre del ogg del juego", "Game ogg filename"), "chatFont.fnt");
        hint->setScale(0.38f);
        hint->setColor({150, 160, 185});
        hint->setPosition({cx, 222.f});
        m_ctx->addChild(hint);
    } else if (kind == QuickButtonSfxKind::Online) {
        m_onlineInput = TextInput::create(140.f / 0.8f, tx("ID de SFX", "SFX ID"), "chatFont.fnt");
        if (m_onlineInput) {
            m_onlineInput->setCommonFilter(CommonFilter::Uint);
            m_onlineInput->setMaxCharCount(10);
            m_onlineInput->setString(m_target->sfxId > 0 ? std::to_string(m_target->sfxId) : "");
            m_onlineInput->setScale(0.8f);
            m_onlineInput->setPosition({cx - 60.f, 244.f});
            m_ctx->addChild(m_onlineInput);
        }
        auto* dl = makeMiniButton(tx("Probar", "Test"), false, [this] {
            syncInputs();
            if (!playQuickButtonSfx(*m_target)) {
                PaimonNotify::show(tx("Descargando o sin ID...", "Downloading or missing ID..."), NotificationIcon::Warning);
            }
            refresh();
        });
        dl->setPosition({cx + 90.f, 244.f});
        m_dynMenu->addChild(dl);
        auto* hint = CCLabelBMFont::create(tx("ID de la libreria de SFX", "SFX library ID"), "chatFont.fnt");
        hint->setScale(0.38f);
        hint->setColor({150, 160, 185});
        hint->setPosition({cx, 222.f});
        m_ctx->addChild(hint);
    } else {
        std::string name = fileNameOf(m_target->sfxPath);
        auto* pick = makeMiniButton(
            name.empty() ? tx("Elegir mp3/ogg/wav", "Choose mp3/ogg/wav") : tx("Cambiar archivo", "Change file"),
            false, [this] { onChooseAudio(); });
        pick->setPosition({cx - 70.f, 244.f});
        m_dynMenu->addChild(pick);
        m_fileLabel = CCLabelBMFont::create(
            name.empty() ? tx("Sin archivo", "No file") : name.c_str(), "chatFont.fnt");
        m_fileLabel->setScale(0.42f);
        m_fileLabel->limitLabelWidth(150.f, 0.42f, 0.2f);
        m_fileLabel->setPosition({cx + 80.f, 244.f});
        m_ctx->addChild(m_fileLabel);
        if (!name.empty()) {
            auto* rm = makeMiniButton("X", false, [this] {
                m_target->sfxPath.clear();
                changed();
            });
            rm->setPosition({cx + 168.f, 244.f});
            m_dynMenu->addChild(rm);
        }
        auto* hint = CCLabelBMFont::create("mp3, ogg, wav, flac", "chatFont.fnt");
        hint->setScale(0.38f);
        hint->setColor({150, 160, 185});
        hint->setPosition({cx, 222.f});
        m_ctx->addChild(hint);
    }

    if (m_volValue) {
        m_volValue->setString(
            fmt::format("{}%", static_cast<int>(std::round(m_target->sfxVolume * 100.f))).c_str());
    }
    if (m_speedValue) {
        m_speedValue->setString(fmt::format("{:.2f}x", m_target->sfxSpeed).c_str());
    }
    if (m_startValue) {
        m_startValue->setString(fmt::format("{}ms", m_target->sfxStartMs).c_str());
    }
    if (m_endValue) {
        std::string endText = m_target->sfxEndMs <= 0
            ? std::string(tx("todo", "full"))
            : fmt::format("{}ms", m_target->sfxEndMs);
        m_endValue->setString(endText.c_str());
    }
    if (m_fadeValue) {
        m_fadeValue->setString(
            fmt::format("{}/{}ms", m_target->sfxFadeInMs, m_target->sfxFadeOutMs).c_str());
    }
    updateDuration();
}

void QuickButtonSfxPopup::updateDuration() {
    if (!m_durLabel) return;
    CustomQuickButton probe = *m_target;
    if (m_gameInput && m_gameInput->isVisible()) {
        probe.sfxPath = std::string(m_gameInput->getString());
    }
    if (m_onlineInput && m_onlineInput->isVisible()) {
        probe.sfxId = std::max(0, utils::numFromString<int>(
            std::string(m_onlineInput->getString())).unwrapOr(0));
    }
    std::string path = resolveQuickButtonSfxPath(probe, false);
    if (path.empty()) {
        m_durLabel->setString(tx("Sin archivo", "No file"));
        return;
    }
    unsigned int ms = 0;
    if (!probeQuickButtonSfxDuration(path, &ms) || ms == 0) {
        m_durLabel->setString(tx("No se pudo leer", "Could not read"));
        return;
    }
    int start = std::max(0, probe.sfxStartMs);
    int end = probe.sfxEndMs > start ? probe.sfxEndMs : static_cast<int>(ms);
    if (end > static_cast<int>(ms)) end = static_cast<int>(ms);
    m_durLabel->setString(
        fmt::format(fmt::runtime(tx("Dura {:.1f}s - suena {:.1f}s", "Length {:.1f}s - plays {:.1f}s")),
                    ms / 1000.f, (end - start) / 1000.f).c_str());
}

void QuickButtonSfxPopup::onChooseAudio() {
    WeakRef<QuickButtonSfxPopup> self = this;
    pt::pickAudio([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto opt = std::move(result).unwrapOr(std::nullopt);
        if (!opt.has_value() || opt->empty()) return;
        auto* p = static_cast<QuickButtonSfxPopup*>(popup.data());
        p->importAudio(*opt);
    });
}

void QuickButtonSfxPopup::importAudio(std::filesystem::path const& src) {
    std::string stem = m_target->id.empty() ? m_target->name : m_target->id;
    std::string dest = importFileToConfigDir(
        src, quickHubSfxDir(), stem,
        [](std::filesystem::path const& srcPath, std::string const& destStr) {
            if (!isQuickHubAudioFile(srcPath)) {
                PaimonNotify::show(tx("Usa mp3, ogg, wav o flac.", "Use mp3, ogg, wav, or flac."), NotificationIcon::Warning);
                return false;
            }
            unsigned int ms = 0;
            if (!probeQuickButtonSfxDuration(destStr, &ms) || ms == 0) {
                PaimonNotify::show(tx("FMOD no pudo abrir ese audio.", "FMOD could not open that audio."), NotificationIcon::Error);
                return false;
            }
            return true;
        });
    if (dest.empty()) return;
    m_target->sfxPath = std::move(dest);
    changed();
}

} // namespace paimon::quickhub
