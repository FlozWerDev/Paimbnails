#include "IconHelpPopup.hpp"

#include "IconMakerKit.hpp"
#include "IconMakerUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <string>
#include <vector>

using namespace geode::prelude;
namespace kit = paimon::icon_maker::gdkit;

namespace paimon::icon_maker {

namespace {

constexpr float kPopupW = 400.f;
constexpr float kPopupH = 280.f;

struct Entry { char const* title; char const* text; cocos2d::ccColor3B accent; };

std::vector<Entry> entriesFor(IconHelpPopup::Topic topic) {
    using paimon::loc::tx;
    switch (topic) {
        case IconHelpPopup::Topic::Canvas:
            return {
                {tx("Elegir tocando", "Tap to select"),
                 tx("Toca cualquier parte del icono y se selecciona esa capa, "
                    "saltando a su zona. No hace falta buscarla en la lista.",
                    "Tap any part of the icon to select that layer and jump to "
                    "its zone. No need to hunt for it in the list."),
                 ui::kAccentZones},
                {tx("Mover y estirar", "Move & resize"),
                 tx("Arrastra dentro de la seleccion para moverla; las cuatro "
                    "esquinas la estiran y el tirador de arriba la gira. Se "
                    "imanta al centro y a los bordes del cuadro guia.",
                    "Drag inside the selection to move it; the four corners "
                    "stretch it and the top handle rotates it. Snaps to the "
                    "center and guide box edges."),
                 ui::kAccentShape},
                {tx("Acercar", "Zoom"),
                 tx("La rueda del raton acerca donde apuntas y arrastrar el "
                    "vacio mueve el encuadre. El boton Ajustar lo devuelve "
                    "todo a su sitio.",
                    "Mouse wheel zooms toward the cursor and dragging empty "
                    "space pans the view. The Fit button resets everything."),
                 ui::kAccentShape},
                {tx("Bloquear", "Lock"),
                 tx("Una capa bloqueada no se mueve ni se estira desde el "
                    "icono. Va bien para el fondo cuando ya esta puesto donde toca.",
                    "A locked layer cannot be moved or stretched on the canvas. "
                    "Handy for a background once it is in place."),
                 ui::kAccentLayers},
                {tx("Cuentagotas", "Eyedropper"),
                 tx("Con el activado, tocar el icono copia ese color a la capa "
                    "que tengas elegida.",
                    "When active, tapping the icon copies that color to your "
                    "selected layer."),
                 ui::kAccentPaint},
            };
        case IconHelpPopup::Topic::Paint:
            return {
                {tx("Color", "Color"),
                 tx("Un color plano para toda la capa. Es lo mas rapido y lo que "
                    "mejor se ve en movimiento.",
                    "A flat color for the whole layer. Fastest to set up and "
                    "clearest in motion."),
                 ui::kAccentPaint},
                {tx("Degradado", "Gradient"),
                 tx("Una mezcla de dos o mas colores. Lineal va de un lado a "
                    "otro; radial sale del centro hacia afuera.",
                    "A blend of two or more colors. Linear goes from one side "
                    "to another; radial radiates outward from the center."),
                 ui::kAccentPaint},
                {tx("Imagen", "Image"),
                 tx("Usa un PNG como pintura: solo se ve dentro de la forma de "
                    "la capa, como si la recortaras.",
                    "Uses a PNG as paint: it only shows inside the layer's "
                    "shape, like a clipping mask."),
                 ui::kAccentPaint},
                {tx("Sombreado 3D", "3D Shading"),
                 tx("Deja que las sombras del dibujo original se noten a traves "
                    "del color. Apagalo si quieres un color completamente plano.",
                    "Lets the original shape's shading show through the color. "
                    "Turn off for a completely flat fill."),
                 ui::kAccentShape},
                {tx("Borde", "Outline"),
                 tx("Dibuja un contorno alrededor de la capa. Un borde oscuro "
                    "hace que el icono se lea mejor en el juego.",
                    "Draws an outline around the layer. A dark outline makes "
                    "the icon easier to read in-game."),
                 ui::kAccentShape},
                {tx("Arcoiris", "Rainbow"),
                 tx("La capa se pinta de blanco y el mod le va cambiando el "
                    "tono. Solo se anima en el garaje.",
                    "The layer renders white and the mod cycles its hue live. "
                    "Only animates in the garage."),
                 ui::kAccentProject},
            };
        case IconHelpPopup::Topic::Export:
            return {
                {tx("Usar", "Use"),
                 tx("Compila el icono y lo activa en tu kit ahora mismo. Es lo "
                    "unico que necesitas para jugar con el.",
                    "Builds the icon and equips it right away. That is all you "
                    "need to play with it."),
                 ui::kAccentProject},
                {tx("Colores reales", "Real colors"),
                 tx("El juego suele pintar el icono con tus colores de jugador. "
                    "Con esto activado se ven los colores que tu elegiste.",
                    "The game normally tints icons with your player colors. "
                    "With this on, the exact colors you painted are shown."),
                 ui::kAccentProject},
                {tx("Exportar", "Export"),
                 tx("Genera los archivos (SD, HD y UHD). Puedes abrir la carpeta "
                    "o copiarlos a More Icons para que el icono siga instalado "
                    "aunque quites el mod.",
                    "Generates the files (SD, HD and UHD). You can open the "
                    "folder or copy them to More Icons so the icon stays "
                    "installed even if you remove the mod."),
                 ui::kAccentProject},
                {tx("Compartir", "Share"),
                 tx("Crea un archivo .paimbicon con todo dentro para pasarselo "
                    "a alguien.",
                    "Packages everything into a .paimbicon file to share with "
                    "someone."),
                 ui::kAccentProject},
            };
        case IconHelpPopup::Topic::Basics:
        default:
            return {
                {tx("1. Las zonas", "1. Zones"),
                 tx("Un icono no es una sola imagen: el juego lo arma con "
                    "varias piezas. El Cuerpo lleva tu Color 1, el Detalle tu "
                    "Color 2, el Brillo es el contorno y el Blanco son los ojos. "
                    "Elige una zona arriba y solo editas esa.",
                    "An icon is not one image: the game builds it from pieces. "
                    "Body uses Player Color 1, Detail uses Color 2, Glow is "
                    "the outline and White is the eyes. Pick a zone at the top "
                    "to edit only that part."),
                 ui::kAccentZones},
                {tx("2. Las capas", "2. Layers"),
                 tx("Dentro de una zona apilas capas, como pegatinas. La de mas "
                    "arriba en la lista tapa a las de abajo. Empieza con una y "
                    "agrega mas solo si te hace falta.",
                    "Inside a zone you stack layers like stickers. Higher "
                    "layers in the list cover lower ones. Start with one and "
                    "add more only if needed."),
                 ui::kAccentLayers},
                {tx("3. Pintar", "3. Paint"),
                 tx("Cada capa se pinta con un color, un degradado o una imagen. "
                    "Es lo que mas cambia el resultado, asi que prueba sin "
                    "miedo: puedes deshacer.",
                    "Each layer is painted with a color, gradient or image. "
                    "This changes the look the most, so experiment freely: you "
                    "can always undo."),
                 ui::kAccentPaint},
                {tx("4. Colocar", "4. Place"),
                 tx("Toca una capa en el icono para elegirla y arrastrala para "
                    "moverla. Las esquinas la estiran y el tirador de arriba la gira.",
                    "Tap a layer on the icon to select it and drag to move it. "
                    "The corners stretch it and the top handle rotates it."),
                 ui::kAccentShape},
                {tx("5. Un tema y listo", "5. Quick themes"),
                 tx("Si solo quieres cambiarle el color, en la pestaña Icono hay "
                    "temas que pintan el icono entero de una vez.",
                    "If you only want to recolor it, the Icon tab has themes "
                    "that paint the whole icon in one tap."),
                 ui::kAccentProject},
            };
    }
}

}  // anonymous namespace

IconHelpPopup* IconHelpPopup::create(Topic topic) {
    auto* p = new IconHelpPopup();
    if (p->init(topic)) {
        p->autorelease();
        return p;
    }
    delete p;
    return nullptr;
}

bool IconHelpPopup::init(Topic topic) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    using paimon::loc::tx;
    setTitle(tx("Como funciona", "How It Works"));
    setID("icon-maker-help-popup"_spr);

    auto size = m_mainLayer->getContentSize();

    auto* tabs = kit::makeTabBar(size.width - 30.f,
        {tx("Lo basico", "Basics"), tx("En el icono", "Canvas"),
         tx("Pintura", "Paint"), tx("Usar", "Export")},
        static_cast<int>(topic),
        [this](int index) {
            Ref<IconHelpPopup> self = this;
            Loader::get()->queueInMainThread([self, index] {
                if (self && self->getParent()) {
                    self->showTopic(static_cast<Topic>(index));
                }
            });
        });
    if (tabs) {
        tabs->setPosition({15.f, size.height - 62.f});
        m_mainLayer->addChild(tabs);
    }

    m_body = CCNode::create();
    m_body->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_body);

    showTopic(topic);
    return true;
}

void IconHelpPopup::showTopic(Topic topic) {
    if (!m_body) return;
    m_body->removeAllChildren();

    auto size = m_mainLayer->getContentSize();
    float const cardW = size.width - 30.f;
    float const innerW = kit::cardInnerWidth(cardW);

    std::vector<CCNode*> cards;
    for (auto const& entry : entriesFor(topic)) {
        cards.push_back(kit::makeCard(cardW, entry.title, entry.accent,
                                      {kit::makeHint(innerW, entry.text)}));
    }

    auto* scroll = kit::makeScrollStack({cardW, size.height - 84.f}, cards, 6.f);
    if (scroll) {
        scroll->setPosition({15.f, 12.f});
        m_body->addChild(scroll);
    }
}

}  // namespace paimon::icon_maker
