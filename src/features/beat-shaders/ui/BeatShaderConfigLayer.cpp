#include "BeatShaderConfigLayer.hpp"

#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../services/BeatShaderManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>

using namespace geode::prelude;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;
}

namespace paimon::beat_shaders {

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 300.f;

BeatShaderConfigLayer* BeatShaderConfigLayer::create() {
    auto* ret = new BeatShaderConfigLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool BeatShaderConfigLayer::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    setTitle("Beat Shaders");
    this->addInfoButton("Beat Shaders",
        tx("El fondo del menu se anima siguiendo la musica. Elige un <cy>Estilo</c> y ajusta la "
           "<cy>Intensidad</c> en <cy>Basico</c>. En <cy>Avanzado</c> controlas la reaccion por frecuencias "
           "(<co>graves, medios, agudos</c> y el golpe del beat) y en que pantallas se aplica. "
           "<cr>Restaurar</c> vuelve a los valores por defecto.",
           "Animates the menu background to the music. Pick a <cy>Style</c> and adjust "
           "<cy>Intensity</c> in <cy>Basic</c>. In <cy>Advanced</c>, control frequency response "
           "(<co>bass, mids, highs</c>, and beat punch) and which screens use it. "
           "<cr>Reset</c> restores the default settings."));

    m_cfg     = BeatShaderManager::get().getConfig();
    m_shaders = BeatShaderManager::get().availableShaders();

    m_layerKeys.clear();
    for (auto const& [key, _] : BeatShaderManager::get().availableLayers()) {
        m_layerKeys.push_back(key);
    }

    m_shaderIdx = 0;
    for (size_t i = 0; i < m_shaders.size(); ++i) {
        if (m_shaders[i].id == m_cfg.shaderName) {
            m_shaderIdx = static_cast<int>(i);
            break;
        }
    }

    rebuild();

    auto* resetSpr = ButtonSprite::create(tx("Restaurar", "Reset"), "goldFont.fnt", "GJ_button_06.png", 0.7f);
    if (resetSpr) resetSpr->setScale(0.55f);
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            m_cfg = BeatShaderConfig{};
            m_shaderIdx = 0;
            BeatShaderManager::get().saveConfig(m_cfg);
            for (auto const& key : m_layerKeys) {
                BeatShaderManager::get().setLayerEnabled(key, true);
            }
            // rebuild ui and background outside touch dispatch (see persistandrefresh).
            Ref<BeatShaderConfigLayer> self = this;
            Loader::get()->queueInMainThread([self] {
                if (paimon::isRuntimeShuttingDown()) return;
                BeatShaderManager::get().rebuildBackgrounds();
                if (self && self->getParent()) self->rebuild();
            });
            PaimonNotify::show(tx("Beat Shaders restablecido", "Beat Shaders reset"), NotificationIcon::Success);
        });
    resetBtn->setID("beat-shader-default-btn"_spr);
    resetBtn->setPosition({m_mainLayer->getContentSize().width / 2.f, 20.f});
    m_buttonMenu->addChild(resetBtn);

    return true;
}

void BeatShaderConfigLayer::scheduleRebuild() {
    Ref<BeatShaderConfigLayer> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self && self->getParent()) self->rebuild();
    });
}

void BeatShaderConfigLayer::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
        m_shaderDescLabel = nullptr;
    }

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 36.f - 38.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto fmtPercent = [](double v) { return fmt::format("{}%", static_cast<int>(v * 100.0)); };
    auto fmtTimes   = [](double v) { return fmt::format("x{:.1f}", v); };

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Fondos al ritmo", "Beat Backgrounds"),
        tx("El fondo del menu se mueve siguiendo la musica.", "The menu background reacts to the music."),
        m_cfg.enabled,
        [this](bool v) {
            m_cfg.enabled = v;
            persistAndRefresh(true);
        });

    std::vector<std::string> shaderNames;
    shaderNames.reserve(m_shaders.size());
    for (auto const& s : m_shaders) shaderNames.push_back(s.label);

    auto* styleRow = kit::makeSelectRow(innerW,
        tx("Estilo", "Style"), nullptr,
        shaderNames, m_shaderIdx,
        [this](int idx) {
            if (idx < 0 || idx >= static_cast<int>(m_shaders.size())) return;
            m_shaderIdx = idx;
            m_cfg.shaderName = m_shaders[static_cast<size_t>(idx)].id;
            if (m_shaderDescLabel) {
                m_shaderDescLabel->setString(
                    m_shaders[static_cast<size_t>(idx)].description.c_str());
            }
            persistAndRefresh(true);
        });

    auto* descRow = CCNode::create();
    descRow->setAnchorPoint({0.f, 0.f});
    descRow->setContentSize({innerW, 22.f});
    {
        std::string initial = (m_shaderIdx >= 0 && m_shaderIdx < static_cast<int>(m_shaders.size()))
            ? m_shaders[static_cast<size_t>(m_shaderIdx)].description : "";
        auto* lbl = CCLabelBMFont::create(initial.c_str(), "chatFont.fnt",
            (innerW - 24.f) / 0.46f, kCCTextAlignmentLeft);
        lbl->setScale(0.46f);
        lbl->setAnchorPoint({0.f, 1.f});
        lbl->setColor(kit::kDescColor);
        lbl->setPosition({12.f, 20.f});
        descRow->addChild(lbl);
        m_shaderDescLabel = lbl;
    }

    auto* tabs = kit::makeTabBar(scrollW, {tx("Basico", "Basic"), tx("Avanzado", "Advanced")}, m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, tabs};

    if (m_tab == 0) {
        items.push_back(kit::makeCard(scrollW, tx("Estilo del efecto", "Effect style"), {255, 140, 220},
                                      {styleRow, descRow}));
        items.push_back(kit::makeCard(scrollW, tx("Reaccion a la musica", "Music reaction"), {120, 210, 255}, {
            kit::makeSliderRow(innerW,
                tx("Intensidad", "Intensity"), tx("Fuerza general del efecto.", "Overall strength of the effect."),
                m_cfg.intensity, 0.0, 1.0, fmtPercent,
                [this](double v) { m_cfg.intensity = static_cast<float>(v); persistAndRefresh(false); }),
        }));
        items.push_back(kit::makeHint(scrollW,
            tx("En Avanzado: reaccion por frecuencias (graves, medios, agudos) "
               "y en que pantallas se aplica.",
               "In Advanced: frequency response (bass, mids, highs) "
               "and which screens use it.")));
    } else {
        items.push_back(kit::makeCard(scrollW, tx("Reaccion por frecuencias", "Frequency response"), {120, 210, 255}, {
            kit::makeSliderRow(innerW,
                tx("Graves", "Bass"), tx("Reaccion a los bajos y al bombo.", "Response to low-end and kick."),
                m_cfg.bassMult, 0.0, 3.0, fmtTimes,
                [this](double v) { m_cfg.bassMult = static_cast<float>(v); persistAndRefresh(false); }),
            kit::makeSliderRow(innerW,
                tx("Medios", "Mids"), tx("Reaccion a voces e instrumentos.", "Response to vocals and instruments."),
                m_cfg.midMult, 0.0, 3.0, fmtTimes,
                [this](double v) { m_cfg.midMult = static_cast<float>(v); persistAndRefresh(false); }),
            kit::makeSliderRow(innerW,
                tx("Agudos", "Highs"), tx("Reaccion a platillos y detalles.", "Response to cymbals and crisp highs."),
                m_cfg.trebleMult, 0.0, 3.0, fmtTimes,
                [this](double v) { m_cfg.trebleMult = static_cast<float>(v); persistAndRefresh(false); }),
            kit::makeSliderRow(innerW,
                tx("Golpe del beat", "Beat punch"), tx("Impulso extra en cada golpe del ritmo.", "Extra boost on each beat hit."),
                m_cfg.beatMult, 0.0, 3.0, fmtTimes,
                [this](double v) { m_cfg.beatMult = static_cast<float>(v); persistAndRefresh(false); }),
        }));

        std::vector<CCNode*> layerRows;
        auto layers = BeatShaderManager::get().availableLayers();
        for (size_t i = 0; i < layers.size(); ++i) {
            auto const& [key, name] = layers[i];
            std::string keyCopy = key;
            layerRows.push_back(kit::makeToggleRow(innerW,
                name.c_str(), nullptr,
                BeatShaderManager::get().isLayerEnabled(key),
                [keyCopy](bool v) {
                    BeatShaderManager::get().setLayerEnabled(keyCopy, v);
                    Loader::get()->queueInMainThread([] {
                        if (paimon::isRuntimeShuttingDown()) return;
                        BeatShaderManager::get().rebuildBackgrounds();
                    });
                }));
        }
        if (!layerRows.empty()) {
            items.push_back(kit::makeCard(scrollW, tx("Donde se aplica", "Where to apply"), {130, 240, 170}, layerRows));
        }

        m_shaderDescLabel = nullptr;
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

void BeatShaderConfigLayer::persistAndRefresh(bool shaderChanged) {
    BeatShaderManager::get().saveConfig(m_cfg);
    // callbacks run inside touch dispatch; mutating the graph mid-iteration crashes ~cctargetedtouchhandler.
    if (shaderChanged) {
        Loader::get()->queueInMainThread([] {
            if (paimon::isRuntimeShuttingDown()) return;
            BeatShaderManager::get().rebuildBackgrounds();
        });
    } else {
        // just uniforms — push them onto live sprites without rebuilding.
        Loader::get()->queueInMainThread([] {
            if (paimon::isRuntimeShuttingDown()) return;
            BeatShaderManager::get().refreshLiveSpriteUniforms();
        });
    }
}

} // namespace paimon::beat_shaders
