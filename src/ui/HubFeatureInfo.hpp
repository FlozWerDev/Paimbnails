#pragma once

#include "FeatureInfoPopup.hpp"
#include "../utils/Localization.hpp"
#include <vector>

namespace paimon::ui {

inline std::vector<InfoSection> getGeneralInfo() {
    return {
        {paimon::loc::tx("Idioma", "Language"), paimon::loc::tx("Cambia el idioma de toda la interfaz de Paimbnails. Afecta textos del Hub, popups, notificaciones y paneles.", "Changes the language of the entire Paimbnails interface. Affects Hub texts, popups, notifications, and panels."), {120, 255, 120}},
        {"Auto Update", paimon::loc::tx("Cuando se detecta una nueva version al iniciar el juego, se descarga en segundo plano y se aplica al cerrar GD.", "When a new version is detected at game launch, it downloads in the background and applies when closing GD."), {100, 200, 255}},
        {"Quick Search Key", paimon::loc::tx("Tecla para buscar niveles rapido en el buscador. Se puede cambiar a cualquier tecla.", "Key to quickly search levels in the browser. Can be changed to any key."), {255, 200, 100}},
        {"Realtime Search", paimon::loc::tx("Muestra resultados mientras escribes en el buscador. Tiene un delay configurable para no saturar el servidor.", "Shows results as you type in the search bar. Has a configurable delay to avoid overloading the server."), {255, 170, 220}},
        {"Debug Logs", paimon::loc::tx("Activa logs detallados en la consola de Geode. Solo util para desarrolladores.", "Enables detailed logs in the Geode console. Only useful for developers."), {180, 180, 180}},
        {paimon::loc::tx("Mantenimiento", "Maintenance"), paimon::loc::tx("Limpia archivos temporales, cache de thumbnails y GIFs. Util si el mod se siente lento.", "Clears temporary files, thumbnail cache, and GIFs. Useful if the mod feels slow."), {255, 150, 150}},
    };
}

inline std::vector<InfoSection> getThumbnailsInfo() {
    return {
        {"Thumbnail Size", paimon::loc::tx("Controla el ancho del area de miniatura en las celdas de nivel. Se aplica en listas de niveles (busqueda, saved, featured).", "Controls the width of the thumbnail area in level cells. Applies to level lists (search, saved, featured)."), {100, 200, 255}},
        {"Background Style", paimon::loc::tx("Elige entre blur fuerte, gradiente legacy de colores dominantes o miniatura como fondo de la celda.", "Choose between strong blur, legacy dominant-color gradient, or thumbnail as the cell background."), {100, 200, 255}},
        {"Background Blur/Darkness", paimon::loc::tx("Intensidad del blur y oscuridad del fondo. Solo aplica cuando el estilo es 'thumbnail'.", "Background blur intensity and darkness. Only applies when the style is 'thumbnail'."), {100, 200, 255}},
        {paimon::loc::tx("Galeria Auto-Cycle", "Auto-Cycle Gallery"), paimon::loc::tx("Si un nivel tiene varias fotos, las rota automaticamente en la celda de la lista.", "If a level has multiple photos, automatically cycles through them in the list cell."), {180, 255, 140}},
        {paimon::loc::tx("Transiciones de Galeria", "Gallery Transitions"), paimon::loc::tx("Estilo de animacion al cambiar entre fotos (crossfade, slide, cube, etc). Aplica en celdas y en el popup de galeria.", "Animation style when switching between photos (crossfade, slide, cube, etc.). Applies to cells and the gallery popup."), {180, 255, 140}},
        {"Hover Effects", paimon::loc::tx("Animacion al pasar el mouse sobre una celda de nivel. Incluye zoom, bounce, shake, etc.", "Animation when hovering over a level cell. Includes zoom, bounce, shake, etc."), {255, 200, 100}},
        {"Color Effect", paimon::loc::tx("Filtro de color durante la animacion hover (sepia, glitch, rainbow, etc).", "Color filter during the hover animation (sepia, glitch, rainbow, etc.)."), {255, 200, 100}},
        {"Compact Mode", paimon::loc::tx("Hace las celdas mas cortas para ver mas niveles a la vez. Aplica en listas.", "Makes cells shorter to see more levels at once. Applies to lists."), {255, 170, 220}},
        {paimon::loc::tx("Captura", "Capture"), paimon::loc::tx("Boton en el menu de pausa para tomar screenshots como thumbnails. La tecla es configurable.", "Button in the pause menu to take screenshots as thumbnails. The keybind is configurable."), {255, 150, 150}},
    };
}

inline std::vector<InfoSection> getLevelInfoScreenInfo() {
    return {
        {"Background Style", paimon::loc::tx("Estilo visual del fondo en la pantalla de info del nivel. Opciones: blur, pixel, grayscale, neon-pulse, matrix, CRT, etc.", "Visual style of the background on the level info screen. Options: blur, pixel, grayscale, neon-pulse, matrix, CRT, etc."), {180, 220, 255}},
        {"Extra Effects", paimon::loc::tx("Efectos adicionales que se aplican encima del estilo principal (max 4, separados por coma). Multi-pass de shaders.", "Additional effects applied on top of the main style (max 4, comma-separated). Multi-pass shaders."), {180, 220, 255}},
        {"Effect Intensity", paimon::loc::tx("Fuerza del efecto de fondo (1-10). Afecta blur radius, pixel size, etc segun el estilo.", "Strength of the background effect (1-10). Affects blur radius, pixel size, etc. depending on the style."), {180, 220, 255}},
        {"Background Darkness", paimon::loc::tx("Oscuridad del overlay sobre el thumbnail de fondo. 0 = transparente, 50 = negro total.", "Darkness of the overlay on top of the background thumbnail. 0 = transparent, 50 = pitch black."), {180, 220, 255}},
        {"Dynamic Song", paimon::loc::tx("Reproduce la cancion del nivel en una posicion aleatoria al ver su info. Se detiene al salir.", "Plays the level song at a random position when viewing its info. Stops on exit."), {255, 200, 100}},
        {"Stream Preview", paimon::loc::tx("Si la cancion no esta descargada, hace streaming de un preview que se repite hasta que la descargues.", "If the song is not downloaded, streams a looping preview until you download it."), {255, 200, 100}},
        {"Popup Transitions", paimon::loc::tx("Animacion al navegar entre fotos en el popup de galeria del nivel.", "Animation when navigating between photos in the level gallery popup."), {180, 255, 140}},
        {"Background Transitions", paimon::loc::tx("Animacion del fondo cuando cambia la foto (auto-cycle o navegacion manual).", "Background animation when the photo changes (auto-cycle or manual navigation)."), {180, 255, 140}},
    };
}

inline std::vector<InfoSection> getAudioInfo() {
    return {
        {"Profile Music", paimon::loc::tx("Musica personalizada que suena al ver perfiles de otros jugadores. Cada usuario puede configurar su fragmento.", "Custom music that plays when viewing other players' profiles. Each user can configure their snippet."), {255, 170, 220}},
        {"Crossfade", paimon::loc::tx("Transicion suave entre la musica de fondo y la musica de perfil, en vez de cortar abruptamente.", "Smooth transition between background music and profile music, instead of cutting abruptly."), {255, 170, 220}},
        {"Menu Music Player", paimon::loc::tx("Reproductor con vinilo, biblioteca, playlists y descargas via yt-dlp. Se abre desde el boton de vinilo en el menu.", "Player with vinyl view, library, playlists, and downloads via yt-dlp. Opens from the vinyl button in the menu."), {100, 200, 255}},
        {"Menu Loop", paimon::loc::tx("Sistema de randomizacion del menu loop de GD. Soporta shuffle, blacklist, favoritos y playlists .txt.", "Randomization system for GD's menu loop. Supports shuffle, blacklist, favorites, and .txt playlists."), {100, 200, 255}},
        {paimon::loc::tx("Capas Musicales", "Music Layers"), paimon::loc::tx("Musica diferente por pantalla (menu, editor, browser, etc). Soporta filtros de audio como cave, underwater, nightcore.", "Different music per screen (menu, editor, browser, etc.). Supports audio filters like cave, underwater, nightcore."), {180, 255, 140}},
    };
}

inline std::vector<InfoSection> getBackgroundsInfo() {
    return {
        {paimon::loc::tx("Fondos por Capa", "Per-Layer Backgrounds"), paimon::loc::tx("Cada pantalla del juego puede tener su propio fondo: imagen, video, random o un ID de GD.", "Each game screen can have its own background: image, video, random, or a GD level ID."), {180, 255, 140}},
        {paimon::loc::tx("Capas disponibles", "Available Layers"), "Menu, Level Info, Level Select, Creator, Browser, Search, Leaderboards, Profile.", {180, 255, 140}},
        {"Dark Mode", paimon::loc::tx("Overlay oscuro sobre el fondo. Intensidad configurable por capa.", "Dark overlay on top of the background. Configurable intensity per layer."), {100, 200, 255}},
        {"Shaders", paimon::loc::tx("Filtros visuales por capa: grayscale, sepia, bloom, chromatic, pixelate, etc.", "Visual filters per layer: grayscale, sepia, bloom, chromatic, pixelate, etc."), {100, 200, 255}},
        {"Video Backgrounds", paimon::loc::tx("Soporta videos como fondo. Configurable: FPS, audio, calidad, blur, rotacion.", "Supports videos as backgrounds. Configurable: FPS, audio, quality, blur, rotation."), {255, 200, 100}},
        {paimon::loc::tx("Transiciones", "Transitions"), paimon::loc::tx("Animaciones al cambiar de escena. Estilos: fade, slide, zoom, flip, cube, etc.", "Animations when changing scenes. Styles: fade, slide, zoom, flip, cube, etc."), {255, 170, 220}},
        {"Transparent Background", paimon::loc::tx("Quita el tinte azul de GD en pantallas que no tienen fondo custom de Paimbnails.", "Removes GD's blue tint on screens that do not have a custom Paimbnails background."), {180, 180, 180}},
    };
}

inline std::vector<InfoSection> getExtrasInfo() {
    return {
        {paimon::loc::tx("Mascota (Pet)", "Pet"), paimon::loc::tx("Un compañero animado que sigue tu cursor. Configurable: escala, bounce, trail, idle animation, squish.", "An animated companion that follows your cursor. Configurable: scale, bounce, trail, idle animation, squish."), {255, 200, 100}},
        {"Custom Cursor", paimon::loc::tx("Reemplaza el cursor del sistema con imagenes propias. Estados Idle/Move/Hover/Click, trail, e importacion de cursores de Windows (.cur/.ani) y packs .zip. Se oculta en gameplay.", "Replaces the system cursor with custom images. Idle/Move/Hover/Click states, trail, and Windows cursor (.cur/.ani) & .zip pack import. Hidden during gameplay."), {100, 200, 255}},
        {"Beat Shaders", paimon::loc::tx("Fondos shader animados que reaccionan al ritmo de la musica. Aplican sobre cualquier fondo (default, imagen, video, GIF).", "Animated shader backgrounds that react to the music beat. Apply over any background (default, image, video, GIF)."), {255, 100, 220}},
        {"Dynamic Popup", paimon::loc::tx("Animaciones custom para todos los popups de Paimbnails: slide, elastic, bounce, flip, fold.", "Custom animations for all Paimbnails popups: slide, elastic, bounce, flip, fold."), {180, 255, 140}},
        {"Popup Blur", paimon::loc::tx("Blur en tiempo real detras de los popups con Paiblur. Configurable intensidad y oscuridad.", "Real-time blur behind popups with Paiblur. Configurable intensity and darkness."), {180, 255, 140}},
        {"Profile Image", paimon::loc::tx("Editor de foto de perfil con formas, decoraciones y preview en vivo.", "Profile picture editor with shapes, decorations, and live preview."), {255, 170, 220}},
        {paimon::loc::tx("Rendimiento", "Performance"), paimon::loc::tx("Cache de GIFs en RAM, threads de descarga, disk cache. Ajusta segun tu hardware.", "RAM GIF cache, download threads, disk cache. Adjust according to your hardware."), {255, 150, 150}},
        {paimon::loc::tx("Para Ti (For You)", "For You"), paimon::loc::tx("Recomendaciones personalizadas de niveles basadas en tu historial de juego.", "Personalized level recommendations based on your play history."), {120, 255, 120}},
    };
}

inline std::vector<InfoSection> getObsInfo() {
    return {
        {paimon::loc::tx("Estudio", "Studio"), paimon::loc::tx("Grabar, pausar, silenciar el micro y ver la previa. La grabacion no redibuja el nivel: oculta la UI en el mismo frame y te la vuelve a pintar encima.", "Record, pause, mute mic, and preview. Recording does not redraw the level: it hides the UI in the same frame and draws it back on top for you."), {255, 110, 120}},
        {paimon::loc::tx("Quitar UI", "Hide UI"), paimon::loc::tx("Cada elemento se apaga por separado. Sale de la grabacion y del stream, y sigue visible en tu pantalla.", "Each element toggles individually. Excluded from recording and stream while remaining visible on your screen."), {255, 170, 140}},
        {paimon::loc::tx("Escenas", "Scenes"), paimon::loc::tx("Captura del juego, imagen, webcam, texto, inputs y audio, con posicion, opacidad y croma.", "Game capture, image, webcam, text, inputs, and audio, with position, opacity, and chroma key."), {140, 210, 255}},
        {"Clips", paimon::loc::tx("El replay guarda los ultimos segundos. F9 lo exporta, y tambien puede dispararse en un record, una muerte alta, una moneda o un pico de clicks.", "Replay buffers the last seconds. F9 exports it, and it can also trigger on a new best, high death, coin, or click spike."), {120, 230, 170}},
        {paimon::loc::tx("Salida", "Output"), paimon::loc::tx("Resolucion, FPS, encoder y carpeta. Con FFmpeg puedes transmitir por RTMP o SRT.", "Resolution, FPS, encoder, and output folder. With FFmpeg you can stream over RTMP or SRT."), {255, 200, 110}},
    };
}

inline std::vector<InfoSection> getDiscordInfo() {
    return {
        {"Rich Presence", paimon::loc::tx("Muestra tu actividad de Paimbnails/GD en tu perfil de Discord. Se actualiza en tiempo real.", "Displays your Paimbnails/GD activity on your Discord profile. Updates in real time."), {110, 150, 255}},
        {"Activity Type", paimon::loc::tx("Como Discord etiqueta tu actividad: Playing, Listening, Watching o Competing.", "How Discord labels your activity: Playing, Listening, Watching, or Competing."), {110, 150, 255}},
        {"Banner", paimon::loc::tx("La imagen grande de tu status. Puede ser: logo de Paimbnails, tu fondo de perfil, un asset de Discord o una URL custom.", "The large image of your status. Can be: Paimbnails logo, your profile background, a Discord asset, or a custom URL."), {100, 200, 255}},
        {"Private Mode", paimon::loc::tx("Oculta detalles sensibles como nombres de niveles, creadores e info de perfil.", "Hides sensitive details such as level names, creators, and profile info."), {255, 200, 100}},
        {"Custom Texts", paimon::loc::tx("Puedes reemplazar las lineas auto-generadas con texto personalizado (Details y State).", "You can replace auto-generated lines with custom text (Details and State)."), {180, 255, 140}},
        {"Buttons", paimon::loc::tx("Dos botones configurables debajo de tu status con texto y URL custom (max 32 chars por label).", "Two configurable buttons below your status with custom text and URL (max 32 chars per label)."), {255, 170, 220}},
        {"Idle When Unfocused", paimon::loc::tx("Cambia tu status a idle cuando GD no es la ventana activa.", "Changes your status to idle when GD is not the active window."), {180, 180, 180}},
        {"Elapsed Time", paimon::loc::tx("Muestra un contador de tiempo desde que Paimbnails inicio.", "Shows an elapsed timer since Paimbnails started."), {180, 180, 180}},
    };
}

inline std::vector<InfoSection> getDevInfo() {
    return {
        {paimon::loc::tx("GIF a Sheet", "GIF to Sheet"), paimon::loc::tx("Convierte un GIF animado en un spritesheet PNG en cuadricula + un JSON con frameW/frameH/cols/rows/count/delaysMs. Ideal para animaciones eficientes tipo SheetAnimSprite.", "Converts an animated GIF into a grid PNG spritesheet + a JSON with frameW/frameH/cols/rows/count/delaysMs. Ideal for efficient SheetAnimSprite animations."), {255, 210, 100}},
        {paimon::loc::tx("Para la comunidad", "For the community"), paimon::loc::tx("Herramientas para crear contenido y assets compatibles con Paimbnails. Mas utilidades proximamente.", "Tools to create Paimbnails-compatible content and assets. More utilities coming soon."), {180, 180, 180}},
    };
}

} // namespace paimon::ui
