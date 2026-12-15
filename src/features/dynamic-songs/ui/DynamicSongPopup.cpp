#include "DynamicSongPopup.hpp"

#include "../services/DynamicSongManager.hpp"
#include "../services/DynamicSongSubmerge.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace geode::prelude;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 300.f;

std::vector<std::string> startModeNames() {
    return {
        tx("Al azar", "Random"),
        tx("Desde el principio", "From start"),
        tx("Continuar", "Resume"),
    };
}

std::vector<std::string> rotationNames() {
    return {
        tx("Rotar", "Rotate"),
        tx("Al azar", "Random"),
        tx("Solo la principal", "Main only"),
    };
}

std::vector<std::string> presetNames() {
    return {
        tx("Personalizado", "Custom"),
        tx("Submarino", "Underwater"),
        tx("Amortiguado", "Muffled"),
        tx("Profundo", "Deep"),
        tx("Radio", "Radio"),
    };
}

char const* startModeDescription(paimon::dynsong::StartMode mode) {
    switch (mode) {
        case paimon::dynsong::StartMode::Random:
            return tx(
                "Cae en un punto cualquiera de la cancion, dentro de la zona que elijas.",
                "Starts at a random point in the song within your chosen range.");
        case paimon::dynsong::StartMode::Beginning:
            return tx(
                "Siempre desde el segundo cero.",
                "Always starts from 0:00.");
        case paimon::dynsong::StartMode::Resume:
            return tx(
                "Sigue donde la dejaste en ese nivel. La primera vez cae al azar.",
                "Resumes where you left off in that level. First visit picks a random point.");
        case paimon::dynsong::StartMode::Count:
            break;
    }
    return "";
}

char const* presetDescription(paimon::dynsong::SubmergePreset preset) {
    switch (preset) {
        case paimon::dynsong::SubmergePreset::Underwater:
            return tx(
                "Como escuchar la cancion desde debajo del agua.",
                "Sounds like the song is playing underwater.");
        case paimon::dynsong::SubmergePreset::Muffled:
            return tx(
                "Como si sonara detras de una puerta. Sin cambio de tono.",
                "Sounds like it is behind a closed door. No pitch change.");
        case paimon::dynsong::SubmergePreset::Deep:
            return tx(
                "Mas hondo y mas lento. El corte se nota mucho.",
                "Deeper and slower, with a heavy high-cut filter.");
        case paimon::dynsong::SubmergePreset::Radio:
            return tx(
                "Recortada por arriba y por abajo, como un altavoz pequeño.",
                "Trimmed highs and lows, like a small radio speaker.");
        case paimon::dynsong::SubmergePreset::Custom:
            return tx(
                "Los controles de la pestaña Avanzado mandan.",
                "Controlled by the sliders in the Advanced tab.");
        case paimon::dynsong::SubmergePreset::Count:
            break;
    }
    return "";
}

std::string formatSeconds(double v) { return fmt::format("{:.2f}s", v); }
std::string formatPercent(double v) { return fmt::format("{:.0f}%", v); }
std::string formatHz(double v)      { return fmt::format("{:.0f} Hz", v); }
std::string formatDb(double v)      { return fmt::format("{:+.1f} dB", v); }
std::string formatPitch(double v)   { return fmt::format("x{:.2f}", v); }

} // namespace

namespace paimon::dynsong {

DynamicSongPopup* DynamicSongPopup::create() {
    auto* ret = new DynamicSongPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool DynamicSongPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    setTitle(tx("Cancion Dinamica", "Dynamic Song"));
    this->addInfoButton(
        tx("Cancion Dinamica", "Dynamic Song"),
        tx(
            "Suena la cancion del nivel mientras ves su informacion. En <cy>Buceo</c> eliges si al "
            "darle play la cancion se hunde bajo un filtro en vez de cortarse, y en <cy>Avanzado</c> "
            "ajustas la zona de inicio y el filtro personalizado.",
            "Plays the level's song while viewing its info page. In <cy>Submerge</c> you choose whether "
            "pressing play dips the music under a filter instead of cutting it, and in <cy>Advanced</c> "
            "you configure the start range and custom filter."));

    loadConfig();
    m_cfg = config();

    rebuild();

    auto* resetSpr = paimon::ui::makeButtonSprite(tx("Restaurar", "Reset"), paimon::ui::Btn::Red, 0.f, 0.6f, "bigFont.fnt");
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            this->unschedule(schedule_selector(DynamicSongPopup::previewSurface));
            m_previewing = false;
            m_holdingFilter = false;
            if (!DynamicSongManager::get()->isHandingOff() && SubmergeEffect::get().isEngaged()) {
                SubmergeEffect::get().rampTo(0.f, 0.25f);
            }
            m_cfg = DynamicSongConfig{};
            saveConfig(m_cfg);
            m_cfg = config();
            scheduleRebuild();
            PaimonNotify::show(tx("Cancion Dinamica restablecida", "Dynamic Song reset"), NotificationIcon::Success);
        });
    resetBtn->setID("dynamic-song-default-btn"_spr);
    resetBtn->setPosition({m_mainLayer->getContentSize().width / 2.f, 20.f});
    m_buttonMenu->addChild(resetBtn);

    this->scheduleUpdate();
    return true;
}

void DynamicSongPopup::onExit() {
    this->unschedule(schedule_selector(DynamicSongPopup::previewSurface));
    // a preview or live audition left engaged would leave menu music muffled.
    if (m_previewing || m_holdingFilter) {
        m_previewing = false;
        m_holdingFilter = false;
        if (!DynamicSongManager::get()->isHandingOff()) {
            SubmergeEffect::get().rampTo(0.f, m_cfg.submerge.surfaceSeconds);
        }
    }
    PaimonPopup::onExit();
}

void DynamicSongPopup::update(float dt) {
    m_uiClock += dt;
    kit::stepWheelScroll(m_scroll, m_scrollTargetY, m_scrollTargetSet, dt);

    if (m_holdingFilter && DynamicSongManager::get()->isHandingOff()) {
        m_holdingFilter = false;
        if (m_holdFilterToggle) m_holdFilterToggle->toggle(false);
    }

    if (m_uiClock - m_lastStatusRefresh >= 0.15f) {
        m_lastStatusRefresh = m_uiClock;
        refreshStatus();
    }
}

bool DynamicSongPopup::scrollWheel(float x, float y) {
    return kit::queueWheelScroll(m_scroll, x, y, m_scrollTargetY, m_scrollTargetSet);

}

void DynamicSongPopup::scheduleRebuild() {
    Ref<DynamicSongPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self && self->getParent()) self->rebuild();
    });
}

void DynamicSongPopup::persist() {
    saveConfig(m_cfg);
    // saveconfig normalises and lets a named preset overwrite its tone knobs;
    // mirror the result back so the sliders never show a discarded value.
    m_cfg = config();
}


void DynamicSongPopup::previewDive() {
    if (!m_cfg.submerge.enabled) {
        PaimonNotify::show(tx("Activa el efecto para probarlo", "Enable the effect to test it"), NotificationIcon::Warning);
        return;
    }
    auto* dsm = DynamicSongManager::get();
    if (dsm->isHandingOff()) return;

    m_holdingFilter = false;
    if (m_holdFilterToggle) m_holdFilterToggle->toggle(false);

    m_previewing = true;
    SubmergeEffect::get().bindTarget(dsm->activeChannelControl());
    SubmergeEffect::get().rampTo(1.f, m_cfg.submerge.diveSeconds);

    this->unschedule(schedule_selector(DynamicSongPopup::previewSurface));
    this->scheduleOnce(schedule_selector(DynamicSongPopup::previewSurface),
                       m_cfg.submerge.diveSeconds + 0.45f);
}

void DynamicSongPopup::previewSurface(float) {
    if (!m_previewing) return;
    m_previewing = false;
    if (!DynamicSongManager::get()->isHandingOff()) {
        SubmergeEffect::get().rampTo(0.f, m_cfg.submerge.surfaceSeconds);
    }
}

void DynamicSongPopup::toggleHoldFilter(bool hold) {
    this->unschedule(schedule_selector(DynamicSongPopup::previewSurface));
    m_previewing = false;

    auto* dsm = DynamicSongManager::get();
    if (dsm->isHandingOff()) {
        m_holdingFilter = false;
        if (m_holdFilterToggle) m_holdFilterToggle->toggle(false);
        return;
    }

    if (hold) {
        if (!m_cfg.submerge.enabled) {
            PaimonNotify::show(
                tx("Activa el efecto de buceo en la pestaña Buceo", "Enable the submerge effect in the Submerge tab"),
                NotificationIcon::Warning);
        }
        m_holdingFilter = true;
        SubmergeEffect::get().bindTarget(dsm->activeChannelControl());
        SubmergeEffect::get().rampTo(1.f, std::min(m_cfg.submerge.diveSeconds, 0.35f));
    } else {
        m_holdingFilter = false;
        SubmergeEffect::get().rampTo(0.f, std::min(m_cfg.submerge.surfaceSeconds, 0.5f));
    }
}

void DynamicSongPopup::syncRandomWindowControls() {
    auto syncOne = [](Slider* slider, CCLabelBMFont* lbl, int value, double minV, double maxV) {
        if (slider) {
            float const norm = static_cast<float>(std::clamp((value - minV) / (maxV - minV), 0.0, 1.0));
            slider->setValue(norm);
        }
        if (lbl) {
            lbl->setString(formatPercent(value).c_str());
            lbl->limitLabelWidth(72.f, 0.34f, 0.12f);
        }
    };
    syncOne(m_randomMinSlider, m_randomMinLabel, m_cfg.randomMinPct, 0.0, 90.0);
    syncOne(m_randomMaxSlider, m_randomMaxLabel, m_cfg.randomMaxPct, 5.0, 100.0);
}


CCNode* DynamicSongPopup::makeStatusRow(float width) {
    auto* row = CCNode::create();
    row->setAnchorPoint({0.f, 0.f});
    row->setContentSize({width, 34.f});
    m_statusSubWidth = std::max(80.f, width - 24.f);

    auto* main = CCLabelBMFont::create("--", "bigFont.fnt");
    main->setAnchorPoint({0.f, 1.f});
    main->setScale(0.4f);
    main->setPosition({12.f, 30.f});
    main->setColor(kit::kValueColor);
    row->addChild(main);
    m_statusMain = main;

    auto* sub = CCLabelBMFont::create("", "chatFont.fnt");
    sub->setAnchorPoint({0.f, 1.f});
    sub->setScale(0.44f);
    sub->setPosition({12.f, 14.f});
    sub->setColor(kit::kDescColor);
    row->addChild(sub);
    m_statusSub = sub;

    refreshStatus();
    return row;
}

void DynamicSongPopup::refreshStatus() {
    if (!m_statusMain || !m_statusSub) return;

    auto* dsm = DynamicSongManager::get();
    float const wet = SubmergeEffect::get().wetness();

    char const* state = tx("Inactivo", "Idle");
    switch (dsm->getState()) {
        case DynState::Idle:
            if (dsm->isAwaitingDownloadOnly()) state = tx("Esperando descarga", "Waiting download");
            else if (dsm->isStreamingPreviewPending()) state = tx("Cargando stream", "Loading stream");
            else state = tx("Inactivo", "Idle");
            break;
        case DynState::FadingIn:  state = tx("Entrando", "Fading in"); break;
        case DynState::Playing:   state = tx("Sonando", "Playing"); break;
        case DynState::FadingOut: state = tx("Saliendo", "Fading out"); break;
        case DynState::Suspended: state = tx("En pausa", "Paused"); break;
        case DynState::Handoff:   state = tx("Bajo el agua", "Submerged"); break;
    }

    m_statusMain->setString(state);
    m_statusMain->setColor(dsm->isActive() ? kit::kValueColor : kit::kOffColor);

    std::string sub;
    int const levelId = dsm->getCurrentPlayingLevelID();
    if (!dsm->currentLevelName().empty()) {
        sub = dsm->currentLevelName();
    } else if (levelId > 0) {
        sub = fmt::format(fmt::runtime(tx("Nivel {}", "Level {}")), levelId);
    } else if (levelId < 0) {
        sub = tx("Nivel local", "Local level");
    } else {
        sub = tx("Sin nivel", "No level");
    }
    if (!dsm->currentSongDisplayName().empty()) {
        sub += fmt::format("  |  {}", dsm->currentSongDisplayName());
    }
    if (dsm->isStreamingPreview()) sub += "  |  streaming";
    if (wet > 0.005f) sub += fmt::format(fmt::runtime(tx("  |  filtro {:.0f}%", "  |  filter {:.0f}%")), wet * 100.f);
    m_statusSub->setString(sub.c_str());
    m_statusSub->limitLabelWidth(m_statusSubWidth, 0.44f, 0.18f);
}


void DynamicSongPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_scrollTargetSet = false;
    m_statusMain = nullptr;
    m_statusSub  = nullptr;
    m_randomMinSlider = nullptr;
    m_randomMinLabel  = nullptr;
    m_randomMaxSlider = nullptr;
    m_randomMaxLabel  = nullptr;
    m_holdFilterToggle = nullptr;

    auto const content = m_mainLayer->getContentSize();
    float const scrollW = content.width - 24.f;
    float const scrollH = content.height - 36.f - 38.f;
    float const innerW  = kit::cardInnerWidth(scrollW);

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Cancion Dinamica", "Dynamic Song"),
        tx("Suena la cancion del nivel mientras miras su informacion.",
           "Plays the level's song while viewing its info page."),
        Mod::get()->getSettingValue<bool>("dynamic-song"),
        [](bool v) { Mod::get()->setSettingValue<bool>("dynamic-song", v); });

    auto* tabs = kit::makeTabBar(scrollW, {tx("Basico", "Basic"), tx("Buceo", "Submerge"), tx("Avanzado", "Advanced")}, m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, tabs};

    if (m_tab == 0) {
        items.push_back(kit::makeCard(scrollW, tx("Reproduccion", "Playback"), {120, 210, 255}, {
            kit::makeSelectRow(innerW,
                tx("Punto de inicio", "Start position"), startModeDescription(m_cfg.startMode),
                startModeNames(), static_cast<int>(m_cfg.startMode),
                [this](int idx) {
                    m_cfg.startMode = static_cast<StartMode>(std::clamp(idx, 0, 2));
                    persist();
                    scheduleRebuild();
                }),
            kit::makeSelectRow(innerW,
                tx("Si el nivel tiene varias", "Multi-song levels"),
                tx("Que cancion toca en cada visita.", "Which song plays on each visit."),
                rotationNames(), static_cast<int>(m_cfg.rotationMode),
                [this](int idx) {
                    m_cfg.rotationMode = static_cast<RotationMode>(std::clamp(idx, 0, 2));
                    persist();
                }),
            kit::makeSliderRow(innerW,
                tx("Volumen", "Volume"),
                tx("Respecto al volumen de musica del juego.", "Relative to the game's music volume."),
                m_cfg.volumePct, 20.0, 120.0, formatPercent,
                [this](double v) {
                    m_cfg.volumePct = static_cast<int>(std::lround(v));
                    persist();
                }),
            kit::makeSliderRow(innerW,
                tx("Fundido", "Fade"),
                tx("Cuanto tarda en entrar y en salir.", "How long fade-in and fade-out take."),
                m_cfg.fadeSeconds, 0.05, 3.0, formatSeconds,
                [this](double v) { m_cfg.fadeSeconds = static_cast<float>(v); persist(); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Donde suena", "Where it plays"), {130, 240, 170}, {
            kit::makeToggleRow(innerW,
                tx("Niveles oficiales", "Official levels"),
                tx("Tambien en el selector de niveles principales.", "Also play in the main level selector."),
                m_cfg.inLevelSelect,
                [this](bool v) { m_cfg.inLevelSelect = v; persist(); }),
            kit::makeToggleRow(innerW,
                tx("Vista previa online", "Online preview"),
                tx("Si la cancion no esta descargada, la escucha en streaming.",
                   "Streams the song when it is not downloaded locally."),
                m_cfg.streamPreview,
                [this](bool v) { m_cfg.streamPreview = v; persist(); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("En vivo", "Live"), {255, 210, 100},
                                      {makeStatusRow(innerW)}));
    } else if (m_tab == 1) {
        auto& sub = m_cfg.submerge;

        items.push_back(kit::makeCard(scrollW, tx("Al darle play", "On play"), {170, 190, 255}, {
            kit::makeToggleRow(innerW,
                tx("No cortar la musica", "Keep music playing"),
                tx("En vez de callarse, la cancion se hunde bajo un filtro hasta "
                   "que el nivel arranca.",
                   "Instead of stopping, the song dips under a filter until the level starts."),
                sub.enabled,
                [this](bool v) { m_cfg.submerge.enabled = v; persist(); scheduleRebuild(); }),
            kit::makeSelectRow(innerW,
                tx("Estilo", "Style"), presetDescription(sub.preset),
                presetNames(), static_cast<int>(sub.preset),
                [this](int idx) {
                    auto preset = static_cast<SubmergePreset>(std::clamp(idx, 0, 4));
                    if (preset != SubmergePreset::Custom) {
                        bool const wasEnabled = m_cfg.submerge.enabled;
                        auto const timing = m_cfg.submerge;
                        m_cfg.submerge = submergePresetConfig(preset);
                        m_cfg.submerge.enabled        = wasEnabled;
                        m_cfg.submerge.diveSeconds    = timing.diveSeconds;
                        m_cfg.submerge.surfaceSeconds = timing.surfaceSeconds;
                        m_cfg.submerge.onLevelExit    = timing.onLevelExit;
                        m_cfg.submerge.holdSeconds    = timing.holdSeconds;
                    } else {
                        m_cfg.submerge.preset = preset;
                    }
                    persist();
                    scheduleRebuild();
                }),
        }));

        if (sub.enabled) {
            items.push_back(kit::makeCard(scrollW, tx("Tiempos", "Timing"), {255, 165, 210}, {
                kit::makeSliderRow(innerW,
                    tx("Entrada al agua", "Dive time"),
                    tx("Lo que tarda en hundirse al pulsar play.", "How long it takes to submerge on play."),
                    sub.diveSeconds, 0.05, 4.0, formatSeconds,
                    [this](double v) { m_cfg.submerge.diveSeconds = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Salida del agua", "Surface time"),
                    tx("Lo que tarda en volver a sonar limpia.", "How long it takes to return clean."),
                    sub.surfaceSeconds, 0.05, 6.0, formatSeconds,
                    [this](double v) { m_cfg.submerge.surfaceSeconds = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Espera antes de volver", "Hold before surfacing"),
                    tx("Si cierras el popup y no entras al nivel, cuanto espera "
                       "antes de sacar la cancion del agua.",
                       "If you close the popup without entering the level, how long to wait before surfacing."),
                    sub.holdSeconds, 0.1, 5.0, formatSeconds,
                    [this](double v) { m_cfg.submerge.holdSeconds = static_cast<float>(v); persist(); }),
                kit::makeToggleRow(innerW,
                    tx("Al salir del nivel", "On level exit"),
                    tx("Al volver de jugar, la cancion sale del agua en vez de "
                       "aparecer de golpe.",
                       "When returning from playing, the song surfaces smoothly instead of snapping back."),
                    sub.onLevelExit,
                    [this](bool v) { m_cfg.submerge.onLevelExit = v; persist(); }),
                kit::makeButtonRow(innerW,
                    tx("Probar", "Test"),
                    tx("Hunde y saca lo que este sonando ahora mismo.", "Dives and surfaces whatever is playing right now."),
                    tx("Probar", "Test"), [this]() { previewDive(); }),
            }));

            if (sub.preset != SubmergePreset::Custom) {
                items.push_back(kit::makeHint(scrollW,
                    tx("El estilo fija el corte, el volumen, la reverb y el tono. "
                       "Cambia a Personalizado para editarlos en Avanzado.",
                       "The style locks cutoff, volume, reverb, and pitch. Switch to Custom to edit them in Advanced.")));
            }
        } else {
            items.push_back(kit::makeHint(scrollW,
                tx("Con el efecto apagado, al darle play la cancion se apaga con "
                   "un fundido normal.",
                   "When disabled, pressing play fades the song out normally.")));
        }
    } else {
        items.push_back(kit::makeCard(scrollW, tx("Zona aleatoria", "Random range"), {120, 210, 255}, {
            kit::makeSliderRow(innerW,
                tx("Desde", "From"),
                tx("Punto mas temprano donde puede caer.", "Earliest point where playback can start."),
                m_cfg.randomMinPct, 0.0, 90.0, formatPercent,
                [this](double v) {
                    m_cfg.randomMinPct = static_cast<int>(std::lround(v));
                    persist();
                    syncRandomWindowControls();
                },
                &m_randomMinSlider, &m_randomMinLabel),
            kit::makeSliderRow(innerW,
                tx("Hasta", "To"),
                tx("Punto mas tardio donde puede caer.", "Latest point where playback can start."),
                m_cfg.randomMaxPct, 5.0, 100.0, formatPercent,
                [this](double v) {
                    m_cfg.randomMaxPct = static_cast<int>(std::lround(v));
                    persist();
                    syncRandomWindowControls();
                },
                &m_randomMaxSlider, &m_randomMaxLabel),
        }));

        if (m_cfg.submerge.preset == SubmergePreset::Custom) {
            auto const& sub = m_cfg.submerge;
            items.push_back(kit::makeCard(scrollW, tx("Filtro personalizado", "Custom filter"), {255, 140, 220}, {
                kit::makeToggleRow(innerW,
                    tx("Mantener filtro activo", "Hold filter active"),
                    tx("Deja el buceo puesto para ajustar los controles de oido.",
                       "Keeps submerge active so you can tune the sliders by ear."),
                    m_holdingFilter,
                    [this](bool v) { toggleHoldFilter(v); },
                    &m_holdFilterToggle),
                kit::makeSliderRow(innerW,
                    tx("Corte de agudos", "Low-pass cutoff"),
                    tx("Mas a la izquierda = mas tapada.", "Further left = more muffled."),
                    sub.cutoffHz, 120.0, 6000.0, formatHz,
                    [this](double v) { m_cfg.submerge.cutoffHz = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Corte de graves", "High-pass cutoff"),
                    tx("Subelo para quitarle cuerpo, tipo radio.", "Raise it to thin out bass, radio-style."),
                    sub.highpassHz, 20.0, 1600.0, formatHz,
                    [this](double v) { m_cfg.submerge.highpassHz = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Volumen bajo el agua", "Submerged volume"),
                    tx("Cuanto baja mientras esta hundida.", "How much volume drops while submerged."),
                    sub.duckDb, -24.0, 0.0, formatDb,
                    [this](double v) { m_cfg.submerge.duckDb = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Reverb", "Reverb"),
                    tx("Cuanto eco tiene el fondo.", "How much echo the underwater space has."),
                    sub.reverbMix, 0.0, 100.0, formatPercent,
                    [this](double v) { m_cfg.submerge.reverbMix = static_cast<float>(v); persist(); }),
                kit::makeSliderRow(innerW,
                    tx("Tono", "Pitch"),
                    tx("Por debajo de x1.00 la cancion se arrastra.", "Below x1.00 slows the song down."),
                    sub.pitch, 0.5, 1.5, formatPitch,
                    [this](double v) { m_cfg.submerge.pitch = static_cast<float>(v); persist(); }),
                kit::makeButtonRow(innerW,
                    tx("Probar", "Test"),
                    tx("Escucha el filtro sobre la musica actual.", "Preview the filter over the current music."),
                    tx("Probar", "Test"), [this]() { previewDive(); }),
            }));
        } else {
            items.push_back(kit::makeCard(scrollW, tx("Filtro del estilo", "Style filter"), {255, 140, 220}, {
                kit::makeButtonRow(innerW,
                    tx("Personalizar desde este estilo", "Customize from this style"),
                    tx("Copia el corte, volumen, reverb y tono del estilo actual a Personalizado.",
                       "Copies cutoff, volume, reverb, and pitch from the current style into Custom."),
                    tx("Editar", "Edit"),
                    [this]() {
                        auto const timing = m_cfg.submerge;
                        m_cfg.submerge = submergePresetConfig(timing.preset);
                        m_cfg.submerge.preset         = SubmergePreset::Custom;
                        m_cfg.submerge.enabled        = timing.enabled;
                        m_cfg.submerge.diveSeconds    = timing.diveSeconds;
                        m_cfg.submerge.surfaceSeconds = timing.surfaceSeconds;
                        m_cfg.submerge.onLevelExit    = timing.onLevelExit;
                        m_cfg.submerge.holdSeconds    = timing.holdSeconds;
                        persist();
                        scheduleRebuild();
                    },
                    paimon::ui::Btn::Cyan),
            }));
            items.push_back(kit::makeHint(scrollW,
                tx("El filtro lo manda el estilo elegido en la pestaña Buceo. "
                   "Pulsa Editar o elige Personalizado para ajustarlo aqui.",
                   "The filter is controlled by the style selected in the Submerge tab. "
                   "Press Edit or select Custom to adjust it here.")));
        }
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::dynsong
