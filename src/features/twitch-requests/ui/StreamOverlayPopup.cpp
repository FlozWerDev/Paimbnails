#include "StreamOverlayPopup.hpp"

#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/ui/ScrollLayer.hpp>

#include <cmath>
#include <vector>

using namespace geode::prelude;

namespace kit = paimon::configkit;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr char const* kModuleID = "paimbnails.streamoverlay.menu";
constexpr float kPopupWidth = 430.f;
constexpr float kPopupHeight = 305.f;
constexpr ccColor3B kAccent = {166, 112, 255};

} // namespace

StreamOverlayPopup* StreamOverlayPopup::create() {
    auto* ret = new StreamOverlayPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool StreamOverlayPopup::init() {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    setTitle(tx("Overlay para OBS", "OBS Overlay"));
    addCorners();
    addInfoButton(tx("Overlay para OBS", "OBS Overlay"),
        tx("Sirve una <cy>Browser Source</c> privada desde tu propia PC con la cola de "
        "requests, para ponerla en OBS.\n\n"
        "<cg>URL limpia</c>: pegala como Fuente de navegador de 1920x1080 y deja "
        "activado 'Actualizar al activar la escena'. <cj>Vista previa</c> abre una demo "
        "en el navegador aunque la cola este vacia y <cp>Galeria</c> muestra todos los estilos.\n\n"
        "Cada fuente puede forzar su propio look con parametros:\n"
        "<cy>/overlay?style=gd&layout=ticker&anim=bounce&scale=0.8</c>\n\n"
        "El servidor solo escucha en <co>localhost</c>: nadie fuera de tu PC puede abrirlo.",
        "Serves a private <cy>Browser Source</c> from your own PC with the request queue for OBS.\n\n"
        "<cg>Clean URL</c>: paste it as a 1920x1080 Browser Source and enable "
        "'Refresh browser when scene becomes active'. <cj>Preview</c> opens a browser demo "
        "even if the queue is empty, and <cp>Gallery</c> shows all styles.\n\n"
        "Each source can force its own look with query parameters:\n"
        "<cy>/overlay?style=gd&layout=ticker&anim=bounce&scale=0.8</c>\n\n"
        "The server only listens on <co>localhost</c>: nobody outside your PC can open it."));
    paimon::markDynamicPopup(this);
    m_config = streamOverlayConfig();

    auto const content = m_mainLayer->getContentSize();
    float const width = content.width - 24.f;

    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statusLabel->setPosition({content.width / 2.f, content.height - 44.f});
    m_mainLayer->addChild(m_statusLabel);

    auto* tabs = kit::makeTabBar(width, {"General", tx("Estilo", "Style"), tx("Colores", "Colors"), tx("Contenido", "Content")}, m_tab,
        [this](int idx) {
            m_tab = idx;
            scheduleRebuild();
        });
    if (tabs) {
        tabs->setPosition({12.f, content.height - 76.f});
        m_mainLayer->addChild(tabs, 5);
    }

    rebuild();
    scheduleUpdate();
    refreshStatus();
    return true;
}

void StreamOverlayPopup::scheduleRebuild() {
    Ref<StreamOverlayPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (self && self->getParent()) self->rebuild();
    });
}

void StreamOverlayPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_wheelTargetSet = false;

    auto const content = m_mainLayer->getContentSize();
    float const width = content.width - 24.f;
    float const scrollHeight = content.height - 90.f;
    float const inner = kit::cardInnerWidth(width);
    std::vector<CCNode*> items;

    auto toggle = [this](bool StreamOverlayConfig::* member) {
        return [this, member](bool value) {
            this->apply([value, member](StreamOverlayConfig& config) { config.*member = value; });
        };
    };

    if (m_tab == 0) {
        items.push_back(kit::makeCard(width, tx("Servidor local", "Local server"), kAccent, {
            kit::makeHeroToggle(
                inner,
                tx("Overlay para OBS", "OBS Overlay"),
                tx("Sirve una Browser Source privada en tu propia PC.", "Serves a private Browser Source on your own PC."),
                paimon::modules::isEnabled(kModuleID),
                [this](bool enabled) { this->setEnabled(enabled); }
            ),
            kit::makeButtonRow(
                inner,
                tx("URL limpia para OBS", "Clean URL for OBS"),
                tx("Fondo transparente; pegala como Browser Source (1920x1080).", "Transparent background; paste as Browser Source (1920x1080)."),
                tx("Copiar", "Copy"),
                [this] { this->copyOverlayUrl(); }
            ),
            kit::makeButtonRow(
                inner,
                tx("Vista previa animada", "Animated preview"),
                tx("Abre una demo en el navegador aunque la cola este vacia.", "Opens a browser demo even if the queue is empty."),
                tx("Abrir", "Open"),
                [this] { this->openPreview(); }
            ),
            kit::makeButtonRow(
                inner,
                tx("Galeria de estilos", "Style gallery"),
                tx("Compara todos los estilos animados con su link para OBS.", "Compare all animated styles with their OBS link."),
                tx("Abrir", "Open"),
                [this] { this->openGallery(); }
            ),
            kit::makeToggleRow(
                inner,
                tx("Ocultar sin actividad", "Hide when idle"),
                tx("Desaparece si no juegas nada y la cola esta vacia.", "Hides when nothing is being played and the queue is empty."),
                m_config.hideWhenIdle,
                toggle(&StreamOverlayConfig::hideWhenIdle)
            ),
        }));
    } else if (m_tab == 1) {
        items.push_back(kit::makeCard(width, tx("Apariencia y diseño", "Appearance & Layout"), {255, 120, 200}, {
            kit::makeSelectRow(
                inner,
                tx("Estilo visual", "Visual style"), fmt::format(fmt::runtime(tx("{} temas, incluido estilo nativo GD.", "{} themes, including native GD style.")), kStreamOverlayStyleCount).c_str(),
                streamOverlayStyleNames(), static_cast<int>(m_config.style),
                [this](int index) {
                    this->apply([index](StreamOverlayConfig& config) {
                        config.style = static_cast<StreamOverlayStyle>(index);
                    });
                }
            ),
            kit::makeSelectRow(
                inner,
                tx("Diseño", "Layout"), tx("Tarjetas, lateral, cinta, banner, esquina...", "Cards, sidebar, ticker, banner, corner..."),
                streamOverlayLayoutNames(), static_cast<int>(m_config.layout),
                [this](int index) {
                    this->apply([index](StreamOverlayConfig& config) {
                        config.layout = static_cast<StreamOverlayLayout>(index);
                    });
                }
            ),
            kit::makeSelectRow(
                inner,
                tx("Animacion", "Animation"), tx("Como entra el nivel actual y se reordena la cola.", "How the current level enters and the queue reorders."),
                streamOverlayAnimationNames(), static_cast<int>(m_config.animation),
                [this](int index) {
                    this->apply([index](StreamOverlayConfig& config) {
                        config.animation = static_cast<StreamOverlayAnimation>(index);
                    });
                }
            ),
            kit::makeSliderRow(
                inner,
                tx("Proximos niveles", "Upcoming levels"), tx("Cuantos pedidos aparecen debajo del actual.", "How many requests appear below the current one."),
                m_config.nextCount, 1.0, 8.0,
                [](double value) { return fmt::format("{:.0f}", value); },
                [this](double value) {
                    this->apply([value](StreamOverlayConfig& config) {
                        config.nextCount = static_cast<int>(std::round(value));
                    });
                }
            ),
            kit::makeSliderRow(
                inner,
                tx("Escala", "Scale"), tx("Tamaño general dentro de la Browser Source.", "Overall size inside the Browser Source."),
                m_config.scale, .5, 1.6,
                [](double value) { return fmt::format("{:.0f}%", value * 100.0); },
                [this](double value) {
                    this->apply([value](StreamOverlayConfig& config) {
                        config.scale = static_cast<float>(value);
                    });
                }
            ),
            kit::makeSliderRow(
                inner,
                tx("Opacidad del cristal", "Glass opacity"), tx("El resto del overlay sigue transparente.", "The rest of the overlay stays transparent."),
                m_config.opacity, .15, 1.0,
                [](double value) { return fmt::format("{:.0f}%", value * 100.0); },
                [this](double value) {
                    this->apply([value](StreamOverlayConfig& config) {
                        config.opacity = static_cast<float>(value);
                    });
                }
            ),
            kit::makeSliderRow(
                inner,
                tx("Bordes redondeados", "Rounded corners"), tx("Desde recto hasta una tarjeta muy suave.", "From sharp edges to a very soft card."),
                m_config.roundness, 0.0, 34.0,
                [](double value) { return fmt::format("{:.0f} px", value); },
                [this](double value) {
                    this->apply([value](StreamOverlayConfig& config) {
                        config.roundness = static_cast<float>(value);
                    });
                }
            ),
        }));
    } else if (m_tab == 2) {
        items.push_back(kit::makeCard(width, tx("Paleta personalizada", "Custom Palette"), {255, 205, 61}, {
            kit::makeToggleRow(
                inner,
                tx("Usar mis colores", "Use my colors"),
                tx("Reemplaza la paleta del estilo por estos tres colores.", "Replaces the style palette with these three colors."),
                m_config.customColors,
                toggle(&StreamOverlayConfig::customColors)
            ),
            kit::makeColorRow(
                inner, tx("Color principal", "Accent color"), tx("Luces, progreso y detalles activos.", "Highlights, progress, and active accents."),
                m_config.accent,
                [this](ccColor3B color) {
                    this->apply([color](StreamOverlayConfig& config) { config.accent = color; });
                }
            ),
            kit::makeColorRow(
                inner, tx("Fondo / cristal", "Background / glass"), tx("Tono base de las tarjetas.", "Base tone of the cards."),
                m_config.background,
                [this](ccColor3B color) {
                    this->apply([color](StreamOverlayConfig& config) { config.background = color; });
                }
            ),
            kit::makeColorRow(
                inner, tx("Texto", "Text"), tx("Color principal de nombres y datos.", "Main color for names and stats."),
                m_config.text,
                [this](ccColor3B color) {
                    this->apply([color](StreamOverlayConfig& config) { config.text = color; });
                }
            ),
        }));
    } else {
        items.push_back(kit::makeCard(width, tx("Datos mostrados", "Displayed Info"), {105, 210, 255}, {
            kit::makeToggleRow(inner, tx("Creador", "Creator"), tx("Muestra quien creo cada nivel.", "Shows who created each level."),
                m_config.showAuthor, toggle(&StreamOverlayConfig::showAuthor)),
            kit::makeToggleRow(inner, tx("Solicitante", "Requester"), tx("Muestra quien lo pidio en el chat o la web.", "Shows who requested it in chat or web."),
                m_config.showRequester, toggle(&StreamOverlayConfig::showRequester)),
            kit::makeToggleRow(inner, tx("ID del nivel", "Level ID"), tx("Util para que el publico pueda buscarlo.", "Useful so viewers can look it up."),
                m_config.showLevelID, toggle(&StreamOverlayConfig::showLevelID)),
            kit::makeToggleRow(inner, tx("Progreso en vivo", "Live progress"), tx("Barra y porcentaje del nivel actual.", "Progress bar and percentage of current level."),
                m_config.showProgress, toggle(&StreamOverlayConfig::showProgress)),
            kit::makeToggleRow(inner, tx("Total de la cola", "Queue total"), tx("Contador de pendientes en la cabecera.", "Pending counter in the header."),
                m_config.showQueueCount, toggle(&StreamOverlayConfig::showQueueCount)),
            kit::makeToggleRow(inner, tx("Dificultad y estrellas", "Difficulty & stars"), tx("Cara de dificultad, estrellas y duracion.", "Difficulty face, stars, and length."),
                m_config.showDifficulty, toggle(&StreamOverlayConfig::showDifficulty)),
            kit::makeToggleRow(inner, tx("Plataforma", "Platform"), tx("Etiqueta de Twitch, YouTube, Kick, TikTok o web.", "Badge for Twitch, YouTube, Kick, TikTok, or web."),
                m_config.showPlatform, toggle(&StreamOverlayConfig::showPlatform)),
            kit::makeToggleRow(inner, tx("Intentos y mejor marca", "Attempts & best"), tx("Intento actual, practica y record.", "Current attempt, practice, and best."),
                m_config.showAttempts, toggle(&StreamOverlayConfig::showAttempts)),
            kit::makeToggleRow(inner, tx("Estadisticas del directo", "Stream stats"), tx("Recibidos, jugados y espera media.", "Received, played, and average wait."),
                m_config.showStats, toggle(&StreamOverlayConfig::showStats)),
        }));

        items.push_back(kit::makeCard(width, tx("Efectos y avisos en OBS", "Effects & OBS Alerts"), {255, 150, 90}, {
            kit::makeToggleRow(inner, tx("Aviso de nuevo request", "New request alert"), tx("Notificacion animada dentro de OBS.", "Animated notification inside OBS."),
                m_config.showAlerts, toggle(&StreamOverlayConfig::showAlerts)),
            kit::makeToggleRow(inner, tx("Sonido del aviso", "Alert sound"), tx("Activa 'Controlar audio via OBS' en la fuente.", "Enable 'Control audio via OBS' in the source."),
                m_config.alertSound, toggle(&StreamOverlayConfig::alertSound)),
            kit::makeToggleRow(inner, tx("Celebracion al completar", "Completion celebration"), tx("Confeti al 100% y aviso de nuevo record.", "Confetti at 100% and new best alert."),
                m_config.showCelebration, toggle(&StreamOverlayConfig::showCelebration)),
            kit::makeToggleRow(inner, tx("Particulas de fondo", "Background particles"), tx("Nieve, brasas o estrellas segun el estilo.", "Snow, embers, or stars depending on style."),
                m_config.showParticles, toggle(&StreamOverlayConfig::showParticles)),
        }));
    }

    m_scroll = kit::makeScrollStack({width, scrollHeight}, items);
    if (m_scroll) {
        m_scroll->setPosition({12.f, 8.f});
        m_mainLayer->addChild(m_scroll);
    }
}

void StreamOverlayPopup::apply(std::function<void(StreamOverlayConfig&)> const& change) {
    change(m_config);
    setStreamOverlayConfig(m_config);
}

void StreamOverlayPopup::setEnabled(bool enabled) {
    paimon::modules::setEnabled(kModuleID, enabled);
    StreamOverlayServer::get().restart();
    refreshStatus();
}

void StreamOverlayPopup::copyOverlayUrl() {
    auto const url = StreamOverlayServer::get().overlayUrl();
    geode::utils::clipboard::write(url);
    if (!StreamOverlayServer::get().isRunning()) {
        PaimonNotify::show(tx("Link copiado; enciende el overlay para usarlo", "Link copied; turn on the overlay to use it"), NotificationIcon::Warning);
        return;
    }
    PaimonNotify::show(tx("Link de OBS copiado", "OBS link copied"), NotificationIcon::Success);
}

void StreamOverlayPopup::openOverlayPage(std::string const& url, char const* warn) {
    if (!StreamOverlayServer::get().isRunning()) {
        PaimonNotify::show(warn, NotificationIcon::Warning);
        return;
    }
    geode::utils::web::openLinkInBrowser(url);
}

void StreamOverlayPopup::openPreview() {
    openOverlayPage(StreamOverlayServer::get().previewUrl(),
        tx("Enciende el overlay antes de abrir la vista previa", "Turn on the overlay before opening preview"));
}

void StreamOverlayPopup::openGallery() {
    openOverlayPage(StreamOverlayServer::get().galleryUrl(),
        tx("Enciende el overlay antes de abrir la galeria", "Turn on the overlay before opening gallery"));
}

void StreamOverlayPopup::refreshStatus() {
    auto& server = StreamOverlayServer::get();
    std::string text = paimon::modules::isEnabled(kModuleID)
        ? server.statusText() + "  -  " + server.overlayUrl()
        : std::string(tx("Apagado  -  activalo para usar el link local", "Off  -  enable it to use the local link"));
    if (text == m_lastStatus || !m_statusLabel) return;
    m_lastStatus = text;
    m_statusLabel->setString(text.c_str());
    m_statusLabel->limitLabelWidth(kPopupWidth - 28.f, 0.42f, 0.22f);
    m_statusLabel->setColor(server.isRunning()
        ? ccColor3B{120, 255, 150}
        : ccColor3B{190, 195, 210});
}

void StreamOverlayPopup::update(float dt) {
    if (!kit::hasPopupAbove(this)) {
        kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    }
    m_statusElapsed += dt;
    if (m_statusElapsed >= 0.25f) {
        m_statusElapsed = 0.f;
        refreshStatus();
    }
}

bool StreamOverlayPopup::scrollWheel(float x, float y) {
    if (kit::hasPopupAbove(this)) return false;
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
    return PaimonPopup::scrollWheel(x, y);
}

} // namespace paimon::twitch
