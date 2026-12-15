#include "MenuMusicSettingsPopup.hpp"
#include "components/SpatialStagePreview.hpp"
#include "components/VinylDisc.hpp"
#include "components/NowPlayingToast.hpp"
#include "../services/MenuMusicPlayer.hpp"
#include "../services/MenuMusicLibrary.hpp"
#include "../../../utils/PaimonDrawNode.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 300.f;

std::vector<std::string> const kPresetNames = {
    "Custom", "Original", "Slow + Reverb", "Dreamy", "Bass Boost",
    "Nightcore", "Underwater", "Concert Hall", "Lo-Fi",
};

std::vector<std::string> const kNotificationPrefixes = {
    "Now Playing", "Current Song", "Looping", "Song",
    "Music", "Playing", "[Empty]",
};

std::vector<std::string> spatialPresetNames() {
    return {
        "Custom",
        tx("Apagado", "Off"),
        tx("Estudio", "Studio"),
        tx("Cine", "Cinema"),
        "Arena",
        tx("Orbita", "Orbit"),
        "Dreamwave",
    };
}

std::vector<std::string> spatialMotionNames() {
    return {
        tx("Fijo", "Fixed"),
        tx("Orbita", "Orbit"),
        tx("Vaiven", "Sweep"),
    };
}

char const* presetDescription(paimon::menumusic::MusicEffectsPreset preset) {
    using P = paimon::menumusic::MusicEffectsPreset;
    switch (preset) {
        case P::Custom:      return tx("Tus valores actuales. Cualquier slider cambia el preset a Custom.",
                                       "Your current values. Moving any slider switches the preset to Custom.");
        case P::Original:    return tx("Sonido original, sin efectos ni cambios de velocidad.",
                                       "Original sound, no effects or speed changes.");
        case P::SlowReverb:  return tx("Mas lento, grave y espacioso, con reverb larga.",
                                       "Slower, deeper, and spacious, with long reverb.");
        case P::Dreamy:      return tx("Ambiente suave con reverb amplia y un eco ligero.",
                                       "Soft atmosphere with wide reverb and gentle echo.");
        case P::BassBoost:   return tx("Graves fuertes con margen extra para evitar saturacion.",
                                       "Strong bass with extra headroom to avoid clipping.");
        case P::Nightcore:   return tx("Mas rapido, agudo y brillante.",
                                       "Faster, higher-pitched, and brighter.");
        case P::Underwater:  return tx("Filtro cerrado, graves y una cola de reverb corta.",
                                       "Closed low-pass filter, boosted lows, and short reverb tail.");
        case P::ConcertHall: return tx("Sala grande con reverb densa y reflexiones suaves.",
                                       "Large hall with dense reverb and soft reflections.");
        case P::Lofi:        return tx("Mas lento, calido y con menos agudos.",
                                       "Slower, warmer, and with softer highs.");
        case P::Count:       break;
    }
    return "";
}

char const* spatialPresetDescription(paimon::menumusic::SpatialPreset preset) {
    using P = paimon::menumusic::SpatialPreset;
    switch (preset) {
        case P::Custom:    return tx("Tu escenario actual, listo para ajustar al detalle.",
                                     "Your current stage setup, ready for fine-tuning.");
        case P::Off:       return tx("Audio directo, sin escenario virtual.",
                                     "Direct audio with no virtual stage.");
        case P::Studio:    return tx("Frontal y preciso, con una sala corta y controlada.",
                                     "Front-focused and tight, with a short controlled room.");
        case P::Cinema:    return tx("Escena ancha con profundidad suave para auriculares y parlantes.",
                                     "Wide stage with smooth depth for headphones and speakers.");
        case P::Arena:     return tx("Campo envolvente amplio y una sala grande.",
                                     "Wide surround field and a large hall.");
        case P::Orbit:     return tx("La escena gira lentamente alrededor del oyente.",
                                     "The stage slowly orbits around the listener.");
        case P::Dreamwave: return tx("Campo 360 con vaiven lento y ambiente profundo.",
                                     "360 field with slow sweep and deep ambience.");
        case P::Count:     break;
    }
    return "";
}

std::string formatSpeed(double value) {
    return fmt::format("{:.2f}x", value);
}

std::string formatDb(double value) {
    return fmt::format("{:+.1f} dB", value);
}

std::string formatPercent(double value) {
    return fmt::format("{:.0f}%", value);
}

std::string formatSeconds(double value) {
    return fmt::format("{:.1f}s", value);
}

std::string formatMilliseconds(double value) {
    return fmt::format("{:.0f} ms", value);
}

std::string formatHz(double value) {
    return value >= 1000.0
        ? fmt::format("{:.1f} kHz", value / 1000.0)
        : fmt::format("{:.0f} Hz", value);
}

std::string formatPan(double value) {
    if (std::abs(value) < 0.01) return tx("Centro", "Center");
    return fmt::format("{} {:.0f}%", value < 0.0 ? tx("Izq", "L") : tx("Der", "R"), std::abs(value) * 100.0);
}

std::string formatDegrees(double value) {
    return fmt::format("{:.0f} deg", value);
}

std::string formatDirection(double value) {
    if (std::abs(value) < 1.0) return tx("Frente", "Front");
    if (std::abs(value) > 179.0) return tx("Atras", "Back");
    return fmt::format("{} {:.0f} deg", value < 0.0 ? tx("Izq", "L") : tx("Der", "R"), std::abs(value));
}

std::string formatMotionSpeed(double value) {
    return fmt::format("{:.0f} deg/s", value);
}

template <class T>
T setting(char const* key) {
    return Mod::get()->getSettingValue<T>(key);
}

template <class T>
void setSetting(char const* key, T value) {
    Mod::get()->setSettingValue<T>(key, value);
}

template <class T>
T saved(char const* key, T fallback) {
    return Mod::get()->getSavedValue<T>(key, fallback);
}

template <class T>
void setSaved(char const* key, T value) {
    Mod::get()->setSavedValue(key, value);
}

int optionIndex(std::vector<std::string> const& options, std::string const& value) {
    auto it = std::find(options.begin(), options.end(), value);
    return it == options.end() ? 0 : static_cast<int>(std::distance(options.begin(), it));
}

} // namespace

namespace paimon::menumusic {

MenuMusicSettingsPopup* MenuMusicSettingsPopup::create() {
    auto* ret = new MenuMusicSettingsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

MenuMusicSettingsPopup::~MenuMusicSettingsPopup() {
    MenuMusicEffects::get().setAuditionBypassed(false);
}

bool MenuMusicSettingsPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    setTitle(tx("Configuracion de Musica", "Music Settings"));
    this->addInfoButton(
        tx("Configuracion de Musica", "Music Settings"),
        tx("Los <cg>efectos</c> se aplican en vivo a Menu Music. Cambia cualquier "
           "slider y el preset pasa a <cy>Custom</c>. En <co>Espacial</c>, "
           "<cy>A/B sonido original</c> desactiva los efectos un momento para comparar "
           "sin perder tus ajustes. <cr>Restaurar FX</c> vuelve al sonido original.",
           "These <cg>effects</c> apply live to Menu Music. Moving any "
           "slider switches the preset to <cy>Custom</c>. In <co>Spatial</c>, "
           "<cy>A/B original sound</c> temporarily bypasses effects to compare "
           "without losing your settings. <cr>Reset FX</c> restores the original sound."));

    auto& effects = MenuMusicEffects::get();
    effects.setAuditionBypassed(false);
    effects.loadConfig();
    m_cfg = effects.config();
    rebuild();

    auto* resetSpr = ButtonSprite::create(tx("Restaurar FX", "Reset FX"), "goldFont.fnt", "GJ_button_06.png", 0.4f);
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            MenuMusicEffects::get().applyPreset(MusicEffectsPreset::Original);
            m_cfg = MenuMusicEffects::get().config();
            scheduleRebuild();
            PaimonNotify::show(tx("Efectos restaurados", "Effects reset"), NotificationIcon::Success);
        });
    resetBtn->setID("menu-music-effects-reset-btn"_spr);
    resetBtn->setPosition({m_mainLayer->getContentSize().width / 2.f, 20.f});
    m_buttonMenu->addChild(resetBtn);
    return true;
}

void MenuMusicSettingsPopup::scheduleRebuild() {
    Ref<MenuMusicSettingsPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self && self->getParent()) self->rebuild();
    });
}

void MenuMusicSettingsPopup::persist() {
    m_cfg.preset = MusicEffectsPreset::Custom;
    MenuMusicEffects::get().saveConfig(m_cfg);
    m_cfg = MenuMusicEffects::get().config();
}

void MenuMusicSettingsPopup::persistSpatial() {
    m_cfg.preset = MusicEffectsPreset::Custom;
    m_cfg.spatialPreset = SpatialPreset::Custom;
    if (m_cfg.spatialEnabled) m_cfg.enabled = true;
    MenuMusicEffects::get().saveConfig(m_cfg);
    m_cfg = MenuMusicEffects::get().config();
}

void MenuMusicSettingsPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto const content = m_mainLayer->getContentSize();
    float const scrollW = content.width - 24.f;
    float const scrollH = content.height - 36.f - 38.f;
    float const innerW = kit::cardInnerWidth(scrollW);

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Efectos de Musica", "Music Effects"),
        tx("Se aplican en vivo a las canciones reproducidas por Menu Music.",
           "Applied live to songs played by Menu Music."),
        m_cfg.enabled,
        [this](bool enabled) {
            m_cfg.enabled = enabled;
            persist();
        });

    auto* tabs = kit::makeTabBar(scrollW,
        {"Presets", tx("Sonido", "Sound"), tx("Espacial", "Spatial"), tx("Ambiente", "Ambience"), tx("Disco", "Disc"), "Player"},
        m_tab,
        [this](int tab) {
            m_tab = tab;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, tabs};

    if (m_tab == 0) {
        items.push_back(kit::makeCard(scrollW, "Presets", {255, 190, 100}, {
            kit::makeSelectRow(innerW,
                tx("Estilo", "Style"),
                tx("Se aplica al instante y puedes editarlo despues.", "Applies immediately and can be tweaked afterwards."),
                kPresetNames, static_cast<int>(m_cfg.preset),
                [this](int index) {
                    auto preset = static_cast<MusicEffectsPreset>(
                        std::clamp(index, 0, static_cast<int>(MusicEffectsPreset::Count) - 1));
                    MenuMusicEffects::get().applyPreset(preset);
                    m_cfg = MenuMusicEffects::get().config();
                    scheduleRebuild();
                }),
        }));
        items.push_back(kit::makeHint(scrollW, presetDescription(m_cfg.preset)));
        items.push_back(kit::makeHint(scrollW,
            tx("Prueba Slow + Reverb para el efecto lento y espacial. Los controles "
               "de Sonido y Ambiente convierten el preset en Custom.",
               "Try Slow + Reverb for the slowed, spacious effect. Controls in "
               "Sound and Ambience switch the preset to Custom.")));
    } else if (m_tab == 1) {
        items.push_back(kit::makeCard(scrollW, tx("Tiempo y Mezcla", "Time & Mix"), {120, 210, 255}, {
            kit::makeSliderRow(innerW,
                tx("Velocidad / tono", "Speed / pitch"),
                tx("0.5x es una octava mas grave; 1.0x no cambia nada.", "0.5x is one octave lower; 1.0x is unchanged."),
                m_cfg.speed, 0.5, 1.5, formatSpeed,
                [this](double value) { m_cfg.speed = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Ganancia", "Gain"),
                tx("Volumen propio del efecto, sin tocar el slider del juego.",
                   "Effect gain level, without changing the game's volume slider."),
                m_cfg.gainDb, -12.0, 6.0, formatDb,
                [this](double value) { m_cfg.gainDb = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Balance", "Balance"),
                tx("Mueve la musica entre izquierda y derecha.", "Pans the music between left and right."),
                m_cfg.pan, -1.0, 1.0, formatPan,
                [this](double value) { m_cfg.pan = static_cast<float>(value); persist(); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Ecualizador", "Equalizer"), {255, 150, 210}, {
            kit::makeSliderRow(innerW,
                tx("Graves", "Bass"), nullptr, m_cfg.bassDb, -12.0, 10.0, formatDb,
                [this](double value) { m_cfg.bassDb = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Medios", "Mids"), nullptr, m_cfg.midDb, -12.0, 10.0, formatDb,
                [this](double value) { m_cfg.midDb = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Agudos", "Treble"), nullptr, m_cfg.trebleDb, -12.0, 10.0, formatDb,
                [this](double value) { m_cfg.trebleDb = static_cast<float>(value); persist(); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Filtros", "Filters"), {150, 235, 170}, {
            kit::makeSliderRow(innerW,
                tx("Corte de agudos", "Low-pass cutoff"),
                tx("Bajalo para un sonido apagado o underwater.", "Lower it for a muffled or underwater sound."),
                m_cfg.lowpassHz, 500.0, 22000.0, formatHz,
                [this](double value) { m_cfg.lowpassHz = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Corte de graves", "High-pass cutoff"),
                tx("Subelo para quitar retumbe y frecuencias bajas.", "Raise it to remove rumble and low frequencies."),
                m_cfg.highpassHz, 20.0, 2500.0, formatHz,
                [this](double value) { m_cfg.highpassHz = static_cast<float>(value); persist(); }),
        }));
    } else if (m_tab == 2) {
        items.push_back(kit::makeCard(scrollW, tx("Escena Espacial", "Spatial Stage"), {100, 220, 255}, {
            kit::makeSelectRow(innerW,
                tx("Escena", "Stage"),
                tx("Cambia amplitud, ambiente y movimiento de una vez.", "Changes width, ambience, and motion at once."),
                spatialPresetNames(), static_cast<int>(m_cfg.spatialPreset),
                [this](int index) {
                    auto preset = static_cast<SpatialPreset>(
                        std::clamp(index, 0, static_cast<int>(SpatialPreset::Count) - 1));
                    MenuMusicEffects::get().setAuditionBypassed(false);
                    MenuMusicEffects::get().applySpatialPreset(preset);
                    m_cfg = MenuMusicEffects::get().config();
                    scheduleRebuild();
                }),
            kit::makeToggleRow(innerW,
                tx("Audio espacial", "Spatial audio"),
                tx("Activa el escenario virtual solo para Menu Music.", "Enables the virtual stage only for Menu Music."),
                m_cfg.spatialEnabled,
                [this](bool enabled) {
                    m_cfg.spatialEnabled = enabled;
                    m_cfg.spatialPreset = enabled
                        ? SpatialPreset::Custom : SpatialPreset::Off;
                    persistSpatial();
                }),
        }));

        if (auto* preview = SpatialStagePreview::create(innerW)) {
            items.push_back(kit::makeCard(scrollW, tx("Radar en Vivo", "Live Radar"), {255, 125, 205}, {
                preview,
            }));
        }
        items.push_back(kit::makeHint(scrollW, spatialPresetDescription(m_cfg.spatialPreset)));

        items.push_back(kit::makeCard(scrollW, tx("Geometria", "Geometry"), {135, 170, 255}, {
            kit::makeSliderRow(innerW,
                tx("Amplitud", "Width"),
                tx("0 deg concentra la musica; 360 deg llena todo el campo.",
                   "0 deg focuses the music; 360 deg fills the entire field."),
                m_cfg.spatialWidth, 0.0, 360.0, formatDegrees,
                [this](double value) {
                    m_cfg.spatialWidth = static_cast<float>(value);
                    persistSpatial();
                }),
            kit::makeSliderRow(innerW,
                tx("Direccion", "Direction"),
                tx("Coloca el centro de la escena alrededor del oyente.",
                   "Places the stage center around the listener."),
                m_cfg.spatialAngle, -180.0, 180.0, formatDirection,
                [this](double value) {
                    m_cfg.spatialAngle = static_cast<float>(value);
                    persistSpatial();
                }),
            kit::makeSliderRow(innerW,
                tx("Profundidad", "Depth"),
                tx("Reflexiones propias del escenario, separadas de Reverb.",
                   "Stage reflections, separate from the Reverb tab."),
                m_cfg.spatialRoom, 0.0, 100.0, formatPercent,
                [this](double value) {
                    m_cfg.spatialRoom = static_cast<float>(value);
                    persistSpatial();
                }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Movimiento", "Motion"), {180, 145, 255}, {
            kit::makeSelectRow(innerW,
                tx("Trayectoria", "Path"),
                tx("Fija, vuelta completa o vaiven frontal.", "Fixed, full orbit, or front sweep."),
                spatialMotionNames(), static_cast<int>(m_cfg.spatialMotion),
                [this](int index) {
                    m_cfg.spatialMotion = static_cast<SpatialMotion>(
                        std::clamp(index, 0, static_cast<int>(SpatialMotion::Count) - 1));
                    persistSpatial();
                }),
            kit::makeSliderRow(innerW,
                tx("Velocidad", "Speed"),
                tx("Movimiento lento para no cansar al escuchar.", "Slow motion for comfortable listening."),
                m_cfg.spatialMotionSpeed, 1.0, 60.0, formatMotionSpeed,
                [this](double value) {
                    m_cfg.spatialMotionSpeed = static_cast<float>(value);
                    persistSpatial();
                }),
            kit::makeToggleRow(innerW,
                tx("A/B sonido original", "A/B original sound"),
                tx("Bypass temporal; tus ajustes no se pierden.", "Temporary bypass; your settings are kept."),
                MenuMusicEffects::get().isAuditionBypassed(),
                [](bool bypassed) {
                    MenuMusicEffects::get().setAuditionBypassed(bypassed);
                }),
        }));

        items.push_back(kit::makeHint(scrollW,
            tx("Usa el panner espacial de FMOD: aprovecha surround cuando existe y "
               "mantiene una mezcla compatible en salidas estereo.",
               "Uses FMOD's spatial panner: takes advantage of surround output when available "
               "while staying compatible with stereo.")));
    } else if (m_tab == 3) {
        items.push_back(kit::makeCard(scrollW, "Reverb", {180, 150, 255}, {
            kit::makeSliderRow(innerW,
                tx("Mezcla", "Mix"),
                tx("Cantidad de sonido reverberado.", "Amount of reverberated sound."),
                m_cfg.reverbMix, 0.0, 100.0, formatPercent,
                [this](double value) { m_cfg.reverbMix = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Duracion", "Decay"),
                tx("Tiempo que tarda en apagarse la cola de reverb.", "How long the reverb tail takes to fade."),
                m_cfg.reverbDecay, 0.1, 10.0, formatSeconds,
                [this](double value) { m_cfg.reverbDecay = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Tamaño de sala", "Room size"),
                tx("Controla densidad y difusion del espacio.", "Controls space density and diffusion."),
                m_cfg.reverbRoom, 10.0, 100.0, formatPercent,
                [this](double value) { m_cfg.reverbRoom = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Brillo de reverb", "Reverb brightness"),
                tx("Corte de agudos solo para la cola de reverb.", "High-cut filter applied only to the reverb tail."),
                m_cfg.reverbHighCut, 1000.0, 20000.0, formatHz,
                [this](double value) { m_cfg.reverbHighCut = static_cast<float>(value); persist(); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Eco", "Echo"), {100, 220, 255}, {
            kit::makeSliderRow(innerW,
                tx("Mezcla", "Mix"),
                tx("Cantidad de repeticion que vuelve a la mezcla.", "Amount of echo mixed back into the signal."),
                m_cfg.echoMix, 0.0, 100.0, formatPercent,
                [this](double value) { m_cfg.echoMix = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                tx("Retraso", "Delay"),
                tx("Tiempo entre cada repeticion.", "Time between each echo repeat."),
                m_cfg.echoDelay, 10.0, 1500.0, formatMilliseconds,
                [this](double value) { m_cfg.echoDelay = static_cast<float>(value); persist(); }),
            kit::makeSliderRow(innerW,
                "Feedback",
                tx("Cuanto del eco vuelve a repetirse.", "How much of the echo feeds back into itself."),
                m_cfg.echoFeedback, 0.0, 90.0, formatPercent,
                [this](double value) { m_cfg.echoFeedback = static_cast<float>(value); persist(); }),
        }));
    } else if (m_tab == 4) {
        auto currentStyle = VinylDisc::getSavedStyle();
        auto styleIndex = static_cast<int>(currentStyle);
        auto const& names = VinylDisc::getStyleNames();

        // live preview of the rotating disc
        auto* previewCard = CCNode::create();
        previewCard->setContentSize({scrollW, 94.f});
        previewCard->setAnchorPoint({0.f, 0.f});

        auto* previewBg = PaimonDrawNode::create();
        if (previewBg) {
            CCPoint p[4] = {
                ccp(0.f, 0.f), ccp(scrollW, 0.f),
                ccp(scrollW, 94.f), ccp(0.f, 94.f)
            };
            previewBg->drawPolygon(p, 4, ccc4f(0.06f, 0.06f, 0.09f, 0.85f), 1.f, ccc4f(0.18f, 0.20f, 0.28f, 0.8f));
            previewCard->addChild(previewBg, 0);
        }

        auto* discPreview = VinylDisc::create(36.f, currentStyle);
        if (discPreview) {
            discPreview->setPosition({scrollW * 0.22f, 47.f});
            discPreview->startSpinning();
            if (auto* track = MenuMusicPlayer::get().currentTrack()) {
                if (!track->coverPath.empty()) {
                    discPreview->setCoverFromPath(track->coverPath);
                }
            }
            previewCard->addChild(discPreview, 1);
        }

        auto* previewTitle = CCLabelBMFont::create(tx("Vista Previa en Vivo", "Live Preview"), "goldFont.fnt");
        if (previewTitle) {
            previewTitle->setScale(0.52f);
            previewTitle->setAnchorPoint({0.f, 0.5f});
            previewTitle->setPosition({scrollW * 0.42f, 62.f});
            previewCard->addChild(previewTitle, 2);
        }

        auto* previewSub = CCLabelBMFont::create(names[styleIndex].c_str(), "chatFont.fnt");
        if (previewSub) {
            previewSub->setScale(0.40f);
            previewSub->setAnchorPoint({0.f, 0.5f});
            previewSub->setColor(ccc3(180, 210, 255));
            previewSub->setPosition({scrollW * 0.42f, 36.f});
            previewCard->addChild(previewSub, 2);
        }

        items.push_back(previewCard);

        items.push_back(kit::makeCard(scrollW, tx("Modelo de Disco", "Disc Model"), {255, 190, 100}, {
            kit::makeSelectRow(innerW,
                tx("Estilo", "Style"),
                tx("Elige la estetica visual del vinilo y sus materiales.",
                   "Choose the visual aesthetic and materials of the disc."),
                names, styleIndex,
                [this](int index) {
                    auto style = static_cast<VinylStyle>(std::clamp(index, 0, static_cast<int>(VinylStyle::Count) - 1));
                    VinylDisc::setSavedStyle(style);
                    VinylDisc::reloadAllInstances();
                    scheduleRebuild();
                }),
        }));
        items.push_back(kit::makeHint(scrollW, VinylDisc::getStyleDescription(currentStyle)));

        bool gleam = Mod::get()->getSavedValue<bool>("menuMusicVinylGleam", true);
        bool grooves = Mod::get()->getSavedValue<bool>("menuMusicVinylGrooves", true);
        int labelSizeIdx = Mod::get()->getSavedValue<int>("menuMusicVinylLabelSize", 1);
        double speed = static_cast<double>(Mod::get()->getSavedValue<float>("menuMusicVinylSpeed", 40.f));

        std::vector<std::string> const labelSizes = {
            tx("Clasico (38% - Mas vinilo)", "Classic (38% - More vinyl)"),
            tx("Equilibrado (46% - Proporcion moderna)", "Balanced (46% - Modern ratio)"),
            tx("Grande (54% - Resalta caratula)", "Large (54% - Highlights cover)"),
        };

        items.push_back(kit::makeCard(scrollW, tx("Detalles Visuales", "Visual Details"), {120, 210, 255}, {
            kit::makeToggleRow(innerW,
                tx("Brillo Anisotropico", "Anisotropic Sheen"),
                tx("Proyecta los dos conos de luz especular caracteristicos de los surcos de vinilo.",
                   "Projects the dual specular light cones characteristic of vinyl grooves."),
                gleam,
                [](bool value) {
                    Mod::get()->setSavedValue("menuMusicVinylGleam", value);
                    VinylDisc::reloadAllInstances();
                }),
            kit::makeToggleRow(innerW,
                tx("Surcos y Separadores de Pistas", "Grooves & Track Bands"),
                tx("Renderiza bandas detalladas de micro-surcos de sonido.",
                   "Renders detailed bands of audio micro-grooves."),
                grooves,
                [](bool value) {
                    Mod::get()->setSavedValue("menuMusicVinylGrooves", value);
                    VinylDisc::reloadAllInstances();
                }),
            kit::makeSelectRow(innerW,
                tx("Tamaño de Caratula Central", "Center Label Size"),
                tx("Ajusta la proporcion entre la caratula del disco y el vinilo expuesto.",
                   "Adjusts the ratio between the center cover art and exposed vinyl."),
                labelSizes, labelSizeIdx,
                [](int index) {
                    Mod::get()->setSavedValue("menuMusicVinylLabelSize", index);
                    VinylDisc::reloadAllInstances();
                }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Rotacion y Animacion", "Rotation & Animation"), {150, 235, 170}, {
            kit::makeSliderRow(innerW,
                tx("Velocidad de Giro", "Spin Speed"),
                tx("0 deg/s es detenido; 40 deg/s es estandar; 78 deg/s es rapido.",
                   "0 deg/s is stopped; 40 deg/s is standard; 78 deg/s is fast."),
                speed, 0.0, 100.0,
                [](double v) { return fmt::format("{:.0f} deg/s", v); },
                [](double value) {
                    Mod::get()->setSavedValue("menuMusicVinylSpeed", static_cast<float>(value));
                    VinylDisc::reloadAllInstances();
                }),
            kit::makeToggleRow(innerW,
                tx("Girar solo al reproducir", "Spin only while playing"),
                tx("Pausa la rotacion del disco cuando la cancion este en pausa.",
                   "Pauses disc rotation when the song is paused."),
                Mod::get()->getSavedValue<bool>("menuMusicVinylSpinOnPlayOnly", true),
                [](bool value) {
                    Mod::get()->setSavedValue("menuMusicVinylSpinOnPlayOnly", value);
                    VinylDisc::reloadAllInstances();
                }),
        }));
    } else {
        items.push_back(kit::makeCard(scrollW, tx("Reproduccion", "Playback"), {120, 210, 255}, {
            kit::makeToggleRow(innerW,
                "Menu Music Player",
                tx("Muestra el boton y activa la biblioteca de musica.",
                   "Shows the button and enables the music library."),
                setting<bool>("menuMusicEnable"),
                [](bool value) { setSetting("menuMusicEnable", value); }),
            kit::makeToggleRow(innerW,
                tx("Autoplay al iniciar", "Autoplay on startup"), nullptr,
                saved<bool>("menuMusicAutoplayOnBoot", false),
                [](bool value) { setSaved("menuMusicAutoplayOnBoot", value); }),
            kit::makeToggleRow(innerW,
                tx("Seguir cancion actual", "Follow current song"),
                tx("Hace scroll hasta la cancion que esta sonando.",
                   "Scrolls to the currently playing song."),
                saved<bool>("menuLoopAutoScrollCurrent", true),
                [](bool value) { setSaved("menuLoopAutoScrollCurrent", value); }),
            kit::makeToggleRow(innerW,
                tx("Barra de progreso", "Progress bar"), nullptr,
                setting<bool>("menuLoopShowPlaybackProgress"),
                [](bool value) { setSetting("menuLoopShowPlaybackProgress", value); }),
            kit::makeToggleRow(innerW,
                tx("Miniaturas de nivel", "Level thumbnails"),
                tx("Usa la miniatura del nivel mas popular con esa cancion como portada.",
                   "Uses the most popular level's thumbnail with that song as cover art."),
                saved<bool>("menuMusicThumbnailCovers", true),
                [](bool value) { setSaved("menuMusicThumbnailCovers", value); }),
            kit::makeToggleRow(innerW,
                tx("Atajos de teclado", "Keyboard shortcuts"), nullptr,
                setting<bool>("menuLoopEnableKeyboardShortcuts"),
                [](bool value) { setSetting("menuLoopEnableKeyboardShortcuts", value); }),
            kit::makeSliderRow(innerW,
                tx("Salto adelante / atras", "Skip forward / backward"), nullptr,
                static_cast<double>(setting<std::int64_t>("menuLoopSeekAmountMs")),
                100.0, 30000.0, formatMilliseconds,
                [](double value) {
                    setSetting<std::int64_t>("menuLoopSeekAmountMs",
                        static_cast<std::int64_t>(std::round(value)));
                }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Cambio de Cancion", "Song Switching"), {255, 160, 210}, {
            kit::makeToggleRow(innerW,
                tx("Shuffle continuo", "Constant shuffle"), nullptr,
                setting<bool>("menuLoopConstantShuffle"),
                [](bool value) { setSetting("menuLoopConstantShuffle", value); }),
            kit::makeToggleRow(innerW,
                tx("Recordar ultima cancion", "Remember last song"), nullptr,
                setting<bool>("menuLoopSaveSongOnGameClose"),
                [](bool value) { setSetting("menuLoopSaveSongOnGameClose", value); }),
            kit::makeToggleRow(innerW,
                tx("Nueva cancion al salir de nivel", "New song on level exit"), nullptr,
                setting<bool>("menuLoopRandomizeOnLevelExit"),
                [](bool value) { setSetting("menuLoopRandomizeOnLevelExit", value); }),
            kit::makeToggleRow(innerW,
                tx("Restaurar al salir de nivel", "Restore on level exit"), nullptr,
                setting<bool>("menuLoopRestoreOnLevelExit"),
                [](bool value) { setSetting("menuLoopRestoreOnLevelExit", value); }),
            kit::makeToggleRow(innerW,
                tx("Nueva cancion al salir del editor", "New song on editor exit"), nullptr,
                setting<bool>("menuLoopRandomizeOnEditorExit"),
                [](bool value) { setSetting("menuLoopRandomizeOnEditorExit", value); }),
            kit::makeToggleRow(innerW,
                tx("Restaurar al salir del editor", "Restore on editor exit"), nullptr,
                setting<bool>("menuLoopRestoreOnEditorExit"),
                [](bool value) { setSetting("menuLoopRestoreOnEditorExit", value); }),
        }));

        auto prefix = setting<std::string>("menuLoopCustomPrefix");
        items.push_back(kit::makeCard(scrollW, tx("Notificaciones", "Notifications"), {255, 210, 100}, {
            kit::makeToggleRow(innerW,
                "Now Playing", nullptr,
                setting<bool>("menuLoopEnableNotification"),
                [](bool value) { setSetting("menuLoopEnableNotification", value); }),
            kit::makeSliderRow(innerW,
                tx("Duracion", "Duration"), nullptr,
                setting<double>("menuLoopNotificationTime"),
                0.5, 5.0, formatSeconds,
                [](double value) { setSetting("menuLoopNotificationTime", value); }),
            kit::makeSelectRow(innerW,
                tx("Prefijo", "Prefix"), nullptr,
                kNotificationPrefixes, optionIndex(kNotificationPrefixes, prefix),
                [](int index) {
                    setSetting("menuLoopCustomPrefix",
                        kNotificationPrefixes[std::clamp(index, 0,
                            static_cast<int>(kNotificationPrefixes.size()) - 1)]);
                }),
            kit::makeSelectRow(innerW,
                tx("Animacion", "Animation"),
                tx("Como entra y sale el aviso del menu.", "How the menu toast enters and exits."),
                toastAnimationLabels(),
                static_cast<int>(toastAnimationFromId(setting<std::string>("menuLoopNotificationStyle"))),
                [](int index) {
                    auto const animation = static_cast<ToastAnimation>(
                        std::clamp(index, 0, static_cast<int>(ToastAnimation::Count) - 1));
                    setSetting("menuLoopNotificationStyle", std::string(toastAnimationId(animation)));
                }),
            kit::makeSliderRow(innerW,
                tx("Velocidad de animacion", "Animation speed"),
                tx("0.5x es lento; 2x es el doble de rapido.", "0.5x is slow; 2x is twice as fast."),
                setting<double>("menuLoopNotificationSpeed"), 0.25, 3.0, formatSpeed,
                [](double value) { setSetting("menuLoopNotificationSpeed", value); }),
            kit::makeSliderRow(innerW,
                tx("Intensidad", "Intensity"),
                tx("Cuanto rebota el aviso al entrar.", "How much the toast bounces on entry."),
                setting<double>("menuLoopNotificationIntensity"), 0.0, 1.0,
                [](double value) { return formatPercent(value * 100.0); },
                [](double value) { setSetting("menuLoopNotificationIntensity", value); }),
            kit::makeButtonRow(innerW,
                tx("Vista previa", "Preview"),
                tx("Muestra el aviso con la animacion configurada.", "Shows the toast with the configured animation."),
                tx("Probar", "Test"),
                []() {
                    NowPlayingToast::showPreview(CCDirector::get()->getRunningScene());
                }),
        }));
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::menumusic
