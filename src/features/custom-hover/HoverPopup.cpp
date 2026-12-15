#include "../../ui/PaimonPopup.hpp"
#include "CustomHover.hpp"
#include "../../ui/PaiConfigKit.hpp"
#include "../../ui/PaimonUI.hpp"
#include "../../utils/DynamicPopupRegistry.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/SafeNodeHandle.hpp"
#include "../../core/modules/ModuleRegistry.hpp"
#include "../../core/Settings.hpp"
#include "../icon-copy/ui/IconSetNamePopup.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace paimon::hover {
namespace {

namespace kit = paimon::configkit;
using paimon::loc::tx;

class HoverPopup;
void clearActivePopup(HoverPopup* popup);
void setActivePopup(HoverPopup* popup);

class HoverPopup final : public PaimonPopup {
    std::string key;
    int tab = 0;
    ScrollLayer* scroll = nullptr;
    paimon::SafeNodeHandle<CCNode> preview;
    paimon::SafeNodeHandle<CCMenuItemSpriteExtra> previewButton;
    paimon::SafeNodeHandle<CCLabelBMFont> previewStatus;
    float elapsed = 0.f;
    float flushTimer = -1.f;
    bool pending = false;

    Config config() const {
        return Manager::get().resolve(key);
    }

    void changed(Config value, bool persistNow = true) {
        Manager::get().set(key, value, persistNow);
        elapsed = 0.f;
        if (!persistNow) {
            flushTimer = 0.35f;
        } else {
            flushTimer = -1.f;
        }
    }

    void rebuildLater() {
        if (pending) return;
        pending = true;
        paimon::SafeNodeHandle<HoverPopup> self(this);
        Loader::get()->queueInMainThread([self] {
            auto* owner = self.get();
            if (!owner) return;
            owner->pending = false;
            if (owner->getParent()) owner->rebuild();
        });
    }

    CCNode* slider(char const* name, float Config::*field, float lo, float hi,
                   char const* unit = "") {
        paimon::SafeNodeHandle<HoverPopup> self(this);
        return kit::makeSliderRow(376.f, name, nullptr, config().*field, lo, hi,
            [unit](double value) { return fmt::format("{:.2f}{}", value, unit); },
            [self, field](double value) {
                auto* owner = self.get();
                if (!owner) return;
                auto current = owner->config();
                current.*field = static_cast<float>(value);
                owner->changed(current, false);
            });
    }

    void rebuild() {
        if (scroll) {
            scroll->removeFromParent();
            scroll = nullptr;
        }

        auto& manager = Manager::get();
        auto current = config();
        paimon::SafeNodeHandle<HoverPopup> self(this);

        std::vector<CCNode*> rows;
        rows.push_back(kit::makeHint(396.f, key.empty()
            ? tx("Configuracion global. Ctrl+clic en un boton para personalizarlo.",
                 "Global settings. Ctrl+click a button to customize it.")
            : tx("Boton seleccionado. Los cambios se ven al instante.",
                 "Selected button. Changes apply live.")));
        rows.push_back(kit::makeToggleRow(396.f, "Custom Hover",
            tx("Cursor en PC; deslizar el dedo en movil.", "Cursor on PC; finger drag on mobile."),
            paimon::modules::isEnabled("paimbnails.customhover.global"),
            [](bool enabled) {
                paimon::modules::setEnabled("paimbnails.customhover.global", enabled);
            }));
        rows.push_back(kit::makeTabBar(396.f,
            {tx("Presets", "Presets"), tx("Ajustes", "Settings"), tx("Guardados", "Saved")},
            tab,
            [self](int selected) {
                auto* owner = self.get();
                if (!owner) return;
                owner->tab = selected;
                owner->rebuildLater();
            }));

        if (tab == 0) {
            std::vector<CCNode*> scopeRows;
            scopeRows.push_back(kit::makeToggleRow(376.f, tx("Todos vinculados", "All Linked"),
                tx("Ctrl+D: usa este estilo en todos. Desactiva para recuperar los individuales.",
                   "Ctrl+D: use this style everywhere. Turn off to restore per-button styles."),
                manager.linked, [self](bool enabled) {
                    auto* owner = self.get();
                    if (!owner) return;
                    auto& mgr = Manager::get();
                    if (enabled) {
                        mgr.group(owner->config());
                    } else {
                        mgr.setLinked(false);
                    }
                    owner->rebuildLater();
                }));
            scopeRows.push_back(kit::makeButtonRow(376.f, tx("Elegir boton", "Pick Button"),
                tx("Cierra esta ventana y toca el boton que quieras editar.",
                   "Close this window and tap the button you want to edit."),
                tx("Elegir", "Pick"), [self] {
                    auto* owner = self.get();
                    if (!owner) return;
                    Manager::get().picking = true;
                    owner->onClose(nullptr);
                    Notification::create(
                        tx("Toca un boton para editar su hover (Esc cancela)",
                           "Tap a button to edit its hover (Esc cancels)"),
                        NotificationIcon::Info)->show();
                }));
            if (manager.picking) {
                scopeRows.push_back(kit::makeButtonRow(376.f, tx("Cancelar seleccion", "Cancel Selection"),
                    tx("Desactiva el modo Elegir boton.", "Turns off Pick Button mode."),
                    tx("Cancelar", "Cancel"), [self] {
                        Manager::get().picking = false;
                        if (auto* owner = self.get()) owner->rebuildLater();
                    }, paimon::ui::Btn::Gray));
            }
            rows.push_back(kit::makeCard(396.f, tx("Aplicar a", "Apply to"), {120, 210, 255}, scopeRows));

            std::vector<CCNode*> choices;
            choices.reserve(presets().size());
            for (auto const& preset : presets()) {
                bool const activePreset = configsMatch(current, preset.config);
                choices.push_back(kit::makeButtonRow(
                    376.f,
                    tx(preset.nameEs, preset.nameEn),
                    nullptr,
                    activePreset ? tx("Activo", "Active") : tx("Usar", "Use"),
                    [self, value = preset.config] {
                        auto* owner = self.get();
                        if (!owner) return;
                        owner->changed(value, true);
                        owner->rebuildLater();
                    },
                    activePreset ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Green));
            }
            rows.push_back(kit::makeCard(396.f, tx("24 estilos listos para usar", "24 ready-to-use styles"),
                {255, 210, 100}, choices));
        } else if (tab == 1) {
            rows.push_back(kit::makeCard(396.f, tx("Forma y movimiento", "Shape & Motion"), {120, 210, 255}, {
                kit::makeToggleRow(376.f, tx("Animar este estilo", "Animate this style"), nullptr, current.enabled,
                    [self](bool enabled) {
                        auto* owner = self.get();
                        if (!owner) return;
                        auto value = owner->config();
                        value.enabled = enabled;
                        owner->changed(value, true);
                    }),
                slider(tx("Escala", "Scale"), &Config::scale, .5f, 1.8f, "x"),
                slider(tx("Ancho / alto", "Width / Height"), &Config::stretch, .6f, 1.5f, "x"),
                slider(tx("Desplazamiento vertical", "Vertical Offset"), &Config::lift, -25.f, 25.f, " px"),
                slider(tx("Desplazamiento horizontal", "Horizontal Offset"), &Config::slide, -25.f, 25.f, " px"),
                slider(tx("Rotacion", "Rotation"), &Config::rotation, -180.f, 180.f, " deg")
            }));
            rows.push_back(kit::makeCard(396.f, tx("Tiempo", "Timing"), {255, 200, 100}, {
                kit::makeSelectRow(376.f, tx("Curva", "Easing"), nullptr,
                    {tx("Lineal", "Linear"), tx("Suave", "Smooth"), tx("Rapida", "Fast"),
                     tx("Rebote", "Bounce"), tx("Elastica", "Elastic")},
                    current.easing, [self](int selected) {
                        auto* owner = self.get();
                        if (!owner) return;
                        auto value = owner->config();
                        value.easing = selected;
                        owner->changed(value, true);
                    }),
                slider(tx("Entrada", "Enter"), &Config::enter, .05f, 1.5f, "s"),
                slider(tx("Salida", "Exit"), &Config::exit, .05f, 1.5f, "s"),
                slider(tx("Espera al entrar", "Enter Delay"), &Config::delay, 0.f, 1.f, "s")
            }));
            rows.push_back(kit::makeCard(396.f, tx("Mientras esta encima", "While Hovered"), {220, 150, 255}, {
                kit::makeSelectRow(376.f, tx("Movimiento continuo", "Loop Motion"), nullptr,
                    {tx("Ninguno", "None"), tx("Latido", "Pulse"), tx("Flotar", "Float"),
                     tx("Balanceo", "Sway"), tx("Gelatina", "Jelly")},
                    current.loop, [self](int selected) {
                        auto* owner = self.get();
                        if (!owner) return;
                        auto value = owner->config();
                        value.loop = selected;
                        owner->changed(value, true);
                    }),
                slider(tx("Intensidad", "Intensity"), &Config::amplitude, 0.f, .25f),
                slider(tx("Frecuencia", "Frequency"), &Config::frequency, .2f, 5.f, " Hz")
            }));
            rows.push_back(kit::makeButtonRow(396.f, tx("Restaurar estilo", "Reset Style"),
                tx("Vuelve al hover suave por defecto.", "Restores the default soft hover."),
                tx("Restaurar", "Reset"), [self] {
                    auto* owner = self.get();
                    if (!owner) return;
                    owner->changed(Config{}, true);
                    owner->rebuildLater();
                }, paimon::ui::Btn::Gray));
            if (!key.empty() && !manager.linked && manager.hasOverride(key)) {
                rows.push_back(kit::makeButtonRow(396.f, tx("Heredar global", "Inherit Global"),
                    tx("Elimina el ajuste individual de este boton.",
                       "Removes the individual override for this button."),
                    tx("Heredar", "Inherit"), [self] {
                        auto* owner = self.get();
                        if (!owner) return;
                        Manager::get().removeButton(owner->key);
                        owner->rebuildLater();
                    }, paimon::ui::Btn::Blue));
            }
        } else {
            rows.push_back(kit::makeButtonRow(396.f, tx("Guardar preset", "Save Preset"),
                tx("Hasta 100 presets. El mismo nombre actualiza el existente.",
                   "Up to 100 presets. Same name updates the existing one."),
                tx("Guardar", "Save"), [self] {
                    auto* owner = self.get();
                    if (!owner) return;
                    auto snapshot = owner->config();
                    auto* popup = paimon::iconcopy::IconSetNamePopup::create(
                        tx("Guardar hover", "Save Hover"), "", [self, snapshot](std::string const& name) {
                            if (!Manager::get().savePreset(name, snapshot)) {
                                Notification::create(
                                    tx("Limite de 100 presets", "100-preset limit reached"),
                                    NotificationIcon::Warning)->show();
                                return;
                            }
                            if (auto* ownerRef = self.get()) ownerRef->rebuildLater();
                        });
                    if (popup) kit::showAbove(popup, owner);
                }));
            if (manager.saved.empty()) {
                rows.push_back(kit::makeHint(396.f,
                    tx("Ajusta un estilo y guardalo con tu propio nombre.",
                       "Tune a style and save it under your own name.")));
            }
            for (auto const& [name, saved] : manager.saved) {
                rows.push_back(kit::makeCard(396.f, name.c_str(), {140, 240, 170}, {
                    kit::makeButtonRow(376.f, tx("Aplicar preset", "Apply Preset"), nullptr, tx("Usar", "Use"),
                        [self, saved] {
                            auto* owner = self.get();
                            if (!owner) return;
                            owner->changed(saved, true);
                            owner->rebuildLater();
                        }),
                    kit::makeButtonRow(376.f, tx("Eliminar preset", "Delete Preset"), nullptr, tx("Borrar", "Delete"),
                        [self, name] {
                            createQuickPopup(tx("Eliminar preset", "Delete Preset"),
                                fmt::format(fmt::runtime(tx("Eliminar <cy>{}</c>?", "Delete <cy>{}</c>?")), name),
                                tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
                                [self, name](auto*, bool yes) {
                                    if (!yes) return;
                                    Manager::get().deletePreset(name);
                                    if (auto* owner = self.get()) owner->rebuildLater();
                                });
                        }, paimon::ui::Btn::Red)
                }));
            }
        }

        rows.push_back(kit::makeHint(396.f,
            tx("Vista automatica arriba. Respeta Movimiento reducido. No afecta controles de nivel ni editor.",
               "Auto-preview above. Honors Reduced Motion. Does not affect level or editor controls.")));
        scroll = kit::makeScrollStack({396.f, 196.f}, rows);
        scroll->setPosition({12.f, 14.f});
        m_mainLayer->addChild(scroll);
    }

    void buildPreviewStage() {
        auto* stage = paimon::ui::makeInset({396.f, 48.f}, 95);
        stage->setPosition({12.f, 215.f});
        m_mainLayer->addChild(stage);

        char const* scopeText = Manager::get().linked
            ? tx("Alcance: Todos vinculados", "Scope: All Linked")
            : (key.empty() ? tx("Alcance: Global", "Scope: Global")
                           : tx("Alcance: Boton individual", "Scope: Single Button"));
        auto* scopeLbl = paimon::ui::makeLabel(scopeText, 210.f, 0.36f, paimon::ui::palette::gold);
        scopeLbl->setAnchorPoint({0.f, 0.5f});
        scopeLbl->setPosition({10.f, 34.f});
        stage->addChild(scopeLbl);

        auto* statusLbl = paimon::ui::makeLabel(tx("Vista previa", "Preview"), 210.f, 0.42f, paimon::ui::palette::muted);
        statusLbl->setAnchorPoint({0.f, 0.5f});
        statusLbl->setPosition({10.f, 15.f});
        stage->addChild(statusLbl);
        previewStatus = statusLbl;

        paimon::SafeNodeHandle<HoverPopup> self(this);
        auto* sprite = ButtonSprite::create("Hover", "bigFont.fnt", "GJ_button_01.png", .7f);
        auto* button = CCMenuItemExt::createSpriteExtra(sprite, [self](auto*) {
            if (auto* owner = self.get()) {
                owner->elapsed = 0.f;
            }
        });
        button->setScale(.52f);
        button->setPosition({322.f, 24.f});

        auto* stageMenu = paimon::ui::makeZeroMenu();
        stageMenu->addChild(button);
        stage->addChild(stageMenu);

        preview = sprite;
        previewButton = button;
    }

    bool init(std::string const& target) {
        if (!PaimonPopup::init(420.f, 300.f)) return false;
        key = target;
        setID("custom-hover-popup"_spr);
        paimon::markDynamicPopup(this);
        setTitle("Custom Hover");
        addCorners();
        addInfoButton("Custom Hover",
            tx("Anima los botones cuando pasas el cursor por encima (o deslizas el dedo en "
               "movil).\n\n"
               "<cy>Presets</c>: 24 estilos listos. <cj>Ajustes</c>: forma, movimiento, tiempo "
               "y animacion continua. <cg>Guardados</c>: tus propios estilos.\n\n"
               "La <co>vista previa</c> reproduce el ciclo completo. Respeta Movimiento "
               "reducido y no afecta los controles del nivel ni el lienzo del editor.",
               "Animates buttons when you hover over them (or drag your finger on mobile).\n\n"
               "<cy>Presets</c>: 24 ready-made styles. <cj>Settings</c>: shape, motion, timing, "
               "and loop animation. <cg>Saved</c>: your own styles.\n\n"
               "The <co>preview</c> plays the full cycle. Honors Reduced Motion "
               "and never affects level controls or the editor canvas."));

        buildPreviewStage();
        rebuild();
        scheduleUpdate();
        setActivePopup(this);
        return true;
    }

    void update(float dt) override {
        float const safeDt = std::isfinite(dt) ? std::clamp(dt, 0.f, .05f) : 0.f;
        elapsed += safeDt;

        if (flushTimer >= 0.f) {
            flushTimer -= safeDt;
            if (flushTimer <= 0.f) {
                flushTimer = -1.f;
                Manager::get().saveIfDirty();
            }
        }

        auto* previewNode = preview.get();
        if (!previewNode) return;
        auto* parent = previewNode->getParent();
        if (!parent) return;

        auto const current = sanitize(config());
        float const hold = 1.3f;
        float const pause = 0.6f;
        float const total = std::max(0.1f,
            current.delay + current.enter + hold + current.exit + pause);
        float const cycle = std::fmod(elapsed, total);

        float amount = 0.f;
        char const* phase = tx("Reposo", "Idle");
        if (!current.enabled) {
            phase = tx("Estilo desactivado", "Style disabled");
        } else if (paimon::settings::smoothui::reducedMotion()) {
            phase = tx("Movimiento reducido", "Reduced motion");
        } else if (cycle < current.delay) {
            phase = tx("Espera", "Delay");
        } else if (cycle < current.delay + current.enter) {
            amount = ease((cycle - current.delay) / current.enter, current.easing);
            phase = tx("Entrada", "Enter");
        } else if (cycle < current.delay + current.enter + hold) {
            amount = 1.f;
            phase = tx("En hover", "Hovered");
        } else if (cycle < current.delay + current.enter + hold + current.exit) {
            amount = 1.f - ease((cycle - current.delay - current.enter - hold) / current.exit, 1);
            phase = tx("Salida", "Exit");
        }

        if (auto* status = previewStatus.get()) {
            status->setString(fmt::format(fmt::runtime(tx("Fase: {}", "Phase: {}")), phase).c_str());
            status->limitLabelWidth(210.f, 0.42f, 0.15f);
        }

        auto const currentPose = pose(current, amount, elapsed);
        if (isFinitePose(currentPose)) {
            previewNode->setScaleX(std::max(.1f, currentPose.sx));
            previewNode->setScaleY(std::max(.1f, currentPose.sy));
            previewNode->setRotation(currentPose.rotation);
            auto const size = parent->getContentSize();
            previewNode->setPosition({
                size.width * 0.5f + currentPose.x,
                size.height * 0.5f + currentPose.y
            });
        }
    }

    void onExit() override {
        unscheduleUpdate();
        Manager::get().saveIfDirty();
        clearActivePopup(this);
        PaimonPopup::onExit();
    }

public:
    void groupAll() {
        Manager::get().group(config());
        rebuildLater();
        Notification::create(tx("Hover: todos vinculados", "Hover: all linked"),
            NotificationIcon::Success)->show();
    }

    static HoverPopup* create(std::string const& target) {
        auto* popup = new HoverPopup();
        if (popup->init(target)) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }
};

paimon::SafeNodeHandle<HoverPopup> active;

void setActivePopup(HoverPopup* popup) {
    active = popup;
}

void clearActivePopup(HoverPopup* popup) {
    if (active.get() == popup) {
        active = nullptr;
    }
}

} // namespace

bool popupOpen() {
    return active.get() != nullptr;
}

void groupFromPopup() {
    if (auto* owner = active.get()) {
        owner->groupAll();
    }
}

void open(std::string key) {
    if (!popupOpen()) {
        if (auto* popup = HoverPopup::create(key)) {
            popup->show();
        }
    }
}

} // namespace paimon::hover
