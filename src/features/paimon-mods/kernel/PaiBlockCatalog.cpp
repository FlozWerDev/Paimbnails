#include "PaiBlockCatalog.hpp"

#include <unordered_map>

namespace paimon::mods {

std::vector<BlockDef> const& getBlockCatalog() {
    static std::vector<BlockDef> const catalog = {
        // ── Events (Hat blocks) ──────────────────────────────────────────────
        {
            "event.mod_loaded", BlockCategory::Event, BlockShape::Hat,
            "Al cargar el mod", "When mod loads",
            "Se ejecuta inmediatamente al activar o recargar en caliente.",
            "Runs immediately when hot-loaded or reloaded.",
            CAP_NONE, EVT_MOD_LOADED, false, {}
        },
        {
            "event.interval", BlockCategory::Event, BlockShape::Hat,
            "Cada X segundos", "Every X seconds",
            "Temporizador repetitivo seguro gestionado por el Kernel (min 0.1s).",
            "Safe repeating timer managed by the Kernel (min 0.1s).",
            CAP_NONE, EVT_INTERVAL, false,
            {{"seconds", "Intervalo (s)", "Interval (s)", ValueKind::Number, "1.0", {}}}
        },
        {
            "event.custom_signal", BlockCategory::Event, BlockShape::Hat,
            "Al recibir senal", "When receiving signal",
            "Escucha una senal personalizada enviada con control.broadcast.",
            "Listens for a custom signal broadcast via control.broadcast.",
            CAP_NONE, EVT_CUSTOM_SIGNAL, false,
            {{"signal", "Senal", "Signal", ValueKind::Text, "mi_senal", {}}}
        },
        {
            "event.menu_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir Menu Principal", "When Main Menu opens",
            "Disparado cada vez que entras al MenuLayer.",
            "Fires whenever MenuLayer initializes.",
            CAP_NONE, EVT_MENU_OPENED, false, {}
        },
        {
            "event.creator_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir CreatorLayer", "When Creator menu opens",
            "Disparado al abrir la pantalla de Creator.",
            "Fires whenever CreatorLayer initializes.",
            CAP_NONE, EVT_CREATOR_OPENED, false, {}
        },
        {
            "event.garage_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir Garage (Iconos)", "When Garage opens",
            "Disparado al abrir GJGarageLayer.",
            "Fires when opening the Icon Kit / Garage.",
            CAP_NONE, EVT_GARAGE_OPENED, false, {}
        },
        {
            "event.search_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir Buscador", "When Search opens",
            "Disparado al abrir LevelSearchLayer.",
            "Fires when opening LevelSearchLayer.",
            CAP_NONE, EVT_SEARCH_OPENED, false, {}
        },
        {
            "event.editor_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir Editor de Niveles", "When Level Editor opens",
            "Disparado al abrir LevelEditorLayer.",
            "Fires when opening LevelEditorLayer.",
            CAP_NONE, EVT_EDITOR_OPENED, false, {}
        },
        {
            "event.play_started", BlockCategory::Event, BlockShape::Hat,
            "Al empezar un nivel", "When level starts",
            "Disparado al iniciar una sesion en PlayLayer.",
            "Fires when PlayLayer initializes.",
            CAP_GAMEPLAY_READ, EVT_PLAY_STARTED, false, {}
        },
        {
            "event.play_frame", BlockCategory::Event, BlockShape::Hat,
            "Cada tick del nivel", "Every level tick",
            "Se ejecuta durante el juego (con watchdog de presupuesto).",
            "Runs during gameplay (budget watchdog enforced).",
            CAP_GAMEPLAY_READ, EVT_PLAY_FRAME, false, {}
        },
        {
            "event.player_jump", BlockCategory::Event, BlockShape::Hat,
            "Al saltar / pulsar", "When player jumps",
            "Disparado cada vez que el jugador pulsa salto/clic en nivel.",
            "Fires whenever the player presses jump/click in a level.",
            CAP_GAMEPLAY_READ, EVT_PLAYER_JUMP, false, {}
        },
        {
            "event.player_died", BlockCategory::Event, BlockShape::Hat,
            "Cuando el jugador muere", "When player dies",
            "Disparado al morir el jugador en un nivel.",
            "Fires when the player dies in a level.",
            CAP_GAMEPLAY_READ, EVT_PLAYER_DIED, false, {}
        },
        {
            "event.new_best", BlockCategory::Event, BlockShape::Hat,
            "Al superar tu record", "When beating New Best",
            "Disparado una vez por intento al superar tu mejor porcentaje normal.",
            "Fires once per attempt when beating your normal best percent.",
            CAP_GAMEPLAY_READ, EVT_NEW_BEST, false, {}
        },
        {
            "event.mode_changed", BlockCategory::Event, BlockShape::Hat,
            "Al cambiar de gamemode", "When gamemode changes",
            "Disparado al cambiar entre cube, ship, ball, ufo, wave, robot, spider o swing.",
            "Fires when switching between cube, ship, ball, ufo, wave, robot, spider, or swing.",
            CAP_GAMEPLAY_READ, EVT_MODE_CHANGED, false,
            {{"mode", "Solo modo", "Only mode", ValueKind::Choice, "any", {"any", "cube", "ship", "ball", "ufo", "wave", "robot", "spider", "swing"}}}
        },
        {
            "event.level_completed", BlockCategory::Event, BlockShape::Hat,
            "Al completar el nivel", "When level completes",
            "Disparado al llegar al 100% de un nivel.",
            "Fires when completing a level.",
            CAP_GAMEPLAY_READ, EVT_LEVEL_COMPLETED, false, {}
        },
        {
            "event.level_exit", BlockCategory::Event, BlockShape::Hat,
            "Al salir del nivel", "When exiting level",
            "Disparado al abandonar PlayLayer.",
            "Fires when quitting PlayLayer.",
            CAP_GAMEPLAY_READ, EVT_LEVEL_EXIT, false, {}
        },
        {
            "event.percent_reached", BlockCategory::Event, BlockShape::Hat,
            "Al alcanzar porcentaje", "When percent reached",
            "Disparado la primera vez que superas cierto % en un intento.",
            "Fires once per attempt when passing a target percentage.",
            CAP_GAMEPLAY_READ, EVT_PERCENT_REACHED, false,
            {{"percent", "Porcentaje", "Percent", ValueKind::Number, "50", {}}}
        },
        {
            "event.pause_opened", BlockCategory::Event, BlockShape::Hat,
            "Al pausar el nivel", "When level is paused",
            "Disparado al abrir PauseLayer.",
            "Fires when PauseLayer opens.",
            CAP_NONE, EVT_PAUSE_OPENED, false, {}
        },
        {
            "event.level_info_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir Info de nivel", "When Level Info opens",
            "Disparado al ver la pantalla de un nivel.",
            "Fires when viewing LevelInfoLayer.",
            CAP_NONE, EVT_LEVEL_INFO_OPENED, false, {}
        },
        {
            "event.profile_opened", BlockCategory::Event, BlockShape::Hat,
            "Al abrir un Perfil", "When a Profile opens",
            "Disparado al abrir ProfilePage.",
            "Fires when ProfilePage opens.",
            CAP_NONE, EVT_PROFILE_OPENED, false, {}
        },
        {
            "event.button_clicked", BlockCategory::Event, BlockShape::Hat,
            "Al pulsar boton / asset", "When mod button / asset clicked",
            "Escucha el clic de un boton o asset interactivo creado por este mod.",
            "Handles clicks on a button or interactive asset owned by this mod.",
            CAP_UI_MENU_BUTTON, EVT_BUTTON_CLICKED, false,
            {{"button_id", "ID Boton/Asset", "Button/Asset ID", ValueKind::Text, "my_btn", {}}}
        },
        {
            "event.key_pressed", BlockCategory::Event, BlockShape::Hat,
            "Al pulsar atajo de tecla", "When hotkey pressed",
            "Escucha una tecla segura fuera de cuadros de texto.",
            "Listens for a safe hotkey outside text inputs.",
            CAP_INPUT_HOTKEY, EVT_KEY_PRESSED, false,
            {{"key", "Tecla", "Key", ValueKind::Choice, "F6", {"F2", "F3", "F4", "F6", "F7", "F8", "H", "J", "K", "M", "N", "V", "B"}}}
        },
        {
            "event.beat_pulse", BlockCategory::Event, BlockShape::Hat,
            "En cada golpe de Beat", "On music Beat pulse",
            "Disparado cuando la musica supera el umbral de graves.",
            "Fires when music bass crosses beat threshold.",
            CAP_VISUAL_FX, EVT_BEAT_PULSE, false, {}
        },
        {
            "event.setting_changed", BlockCategory::Event, BlockShape::Hat,
            "Al cambiar un ajuste", "When a setting changes",
            "Se ejecuta en vivo cuando el usuario cambia un ajuste del mod.",
            "Runs live whenever a mod setting is changed.",
            CAP_NONE, EVT_SETTING_CHANGED, false,
            {{"key", "Clave (vacio = todas)", "Key (empty = any)", ValueKind::Text, "", {}}}
        },

        // ── Scene & Live Assets (GD / Geode / Custom PNG + Groups + Vanilla Nodes) ──
        {
            "asset.spawn", BlockCategory::Scene, BlockShape::Command,
            "Colocar Asset (GD/Geode/Custom)", "Spawn Asset (GD/Geode/Custom)",
            "Coloca cualquier sprite de GD, Geode o PNG custom en un layer, con grupo y opcion de boton.",
            "Spawns any GD sprite, Geode sprite, or custom PNG onto a layer, with group & button toggle.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}},
                {"sprite", "Sprite / custom:", "Sprite / custom:", ValueKind::Text, "GJ_starsIcon_001.png", {}},
                {"layer", "Layer destino", "Target layer", ValueKind::Choice, "MenuLayer", {"MenuLayer", "CreatorLayer", "GJGarageLayer", "LevelSearchLayer", "LevelInfoLayer", "ProfilePage", "PlayLayer", "PauseLayer", "LevelEditorLayer", "Any"}},
                {"x", "Pos X (0..569)", "Pos X (0..569)", ValueKind::Number, "284", {}},
                {"y", "Pos Y (0..320)", "Pos Y (0..320)", ValueKind::Number, "160", {}},
                {"scale", "Escala", "Scale", ValueKind::Number, "1.0", {}},
                {"rotation", "Rotacion", "Rotation", ValueKind::Number, "0", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "1.0", {}},
                {"color", "Tinte", "Color tint", ValueKind::Color, "#FFFFFF", {}},
                {"z_order", "Capa Z", "Z-Order", ValueKind::Number, "50", {}},
                {"group", "Grupo", "Group", ValueKind::Text, "default", {}},
                {"as_button", "Actuar como boton", "Act as button", ValueKind::Choice, "false", {"false", "true"}}
            }
        },
        {
            "asset.move", BlockCategory::Scene, BlockShape::Command,
            "Mover Asset o Grupo", "Move Asset or Group",
            "Mueve un asset (id) o grupo entero (group:nombre) suavemente a X,Y.",
            "Smoothly moves a single asset (id) or whole group (group:name) to X,Y.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"x", "X destino", "Target X", ValueKind::Number, "284", {}},
                {"y", "Y destino", "Target Y", ValueKind::Number, "180", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.35", {}}
            }
        },
        {
            "asset.scale", BlockCategory::Scene, BlockShape::Command,
            "Escalar Asset o Grupo", "Scale Asset or Group",
            "Cambia la escala de un asset o grupo con transicion suave.",
            "Smoothly scales an asset or group.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"scale", "Escala", "Scale", ValueKind::Number, "1.25", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "asset.rotate", BlockCategory::Scene, BlockShape::Command,
            "Rotar Asset o Grupo", "Rotate Asset or Group",
            "Rota un asset o grupo a un angulo en grados.",
            "Rotates an asset or group to an angle in degrees.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"angle", "Angulo", "Angle", ValueKind::Number, "15", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "asset.tint", BlockCategory::Scene, BlockShape::Command,
            "Color/Opacidad Asset o Grupo", "Tint/Opacity Asset or Group",
            "Cambia el color y opacidad de un asset o grupo en vivo.",
            "Updates color tint and opacity of an asset or group live.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "1.0", {}}
            }
        },
        {
            "asset.set_visible", BlockCategory::Scene, BlockShape::Command,
            "Mostrar/Ocultar Asset o Grupo", "Show/Hide Asset or Group",
            "Muestra u oculta un asset o grupo segun una condicion.",
            "Conditionally shows or hides an asset or group.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"visible", "Visible", "Visible", ValueKind::Bool, "true", {}}
            }
        },
        {
            "asset.set_button", BlockCategory::Scene, BlockShape::Command,
            "Cambiar modo Boton de Asset", "Toggle Asset Button mode",
            "Activa o desactiva si un asset responde a clics como boton.",
            "Enables or disables clickable button behavior on a spawned asset.",
            CAP_SCENE_ASSETS | CAP_UI_MENU_BUTTON, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}},
                {"as_button", "Actuar como boton", "Act as button", ValueKind::Choice, "true", {"true", "false"}}
            }
        },
        {
            "asset.animate_loop", BlockCategory::Scene, BlockShape::Command,
            "Animacion continua en Asset/Grupo", "Loop animation on Asset/Group",
            "Aplica animacion continua (float, pulse, spin, wobble, rainbow, stop).",
            "Attaches a continuous animation (float, pulse, spin, wobble, rainbow, stop).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"anim", "Animacion", "Animation", ValueKind::Choice, "float", {"float", "pulse", "spin", "wobble", "rainbow", "stop"}},
                {"speed", "Velocidad (0.2..5)", "Speed (0.2..5)", ValueKind::Number, "1.0", {}}
            }
        },
        {
            "asset.remove", BlockCategory::Scene, BlockShape::Command,
            "Eliminar Asset o Grupo", "Remove Asset or Group",
            "Elimina un asset individual o todos los de un grupo (group:nombre).",
            "Removes a single asset or all assets in a group (group:name).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {{"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}}}
        },
        {
            "scene.modify_node", BlockCategory::Scene, BlockShape::Command,
            "Modificar Nodo Vanilla/Geode", "Modify Vanilla/Geode Node",
            "Mueve, escala, oculta o tine cualquier nodo GD por su ID (reversible al desactivar).",
            "Moves, scales, hides, or tints any vanilla/Geode node by Node-ID (auto-reverted on unload).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"node_id", "ID del Nodo GD", "GD Node ID", ValueKind::Text, "main-title", {}},
                {"dx", "Offset X", "Offset X", ValueKind::Number, "0", {}},
                {"dy", "Offset Y", "Offset Y", ValueKind::Number, "0", {}},
                {"scale", "Mult. Escala", "Scale mult", ValueKind::Number, "1.0", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "1.0", {}},
                {"visible", "Visible", "Visible", ValueKind::Choice, "true", {"true", "false"}},
                {"color", "Tinte", "Tint", ValueKind::Color, "#FFFFFF", {}}
            }
        },
        {
            "scene.restore_node", BlockCategory::Scene, BlockShape::Command,
            "Restaurar Nodo Vanilla", "Restore Vanilla Node",
            "Devuelve un nodo GD modificado a su estado original.",
            "Restores a modified vanilla GD node to its original state.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {{"node_id", "ID del Nodo GD", "GD Node ID", ValueKind::Text, "main-title", {}}}
        },
        {
            "scene.goto_layer", BlockCategory::Scene, BlockShape::Command,
            "Ir a Pantalla (Layer)", "Navigate to Layer",
            "Cambia a MenuLayer, CreatorLayer, GJGarageLayer, LevelSearchLayer o LevelSelectLayer.",
            "Safely navigates to MenuLayer, CreatorLayer, GJGarageLayer, LevelSearchLayer, or LevelSelectLayer.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {{"layer", "Pantalla", "Layer", ValueKind::Choice, "GJGarageLayer", {"MenuLayer", "CreatorLayer", "GJGarageLayer", "LevelSearchLayer", "LevelSelectLayer"}}}
        },

        // ── Sensors (Reporters / Booleans) ───────────────────────────────────
        {
            "sensor.percent", BlockCategory::Sensor, BlockShape::Reporter,
            "porcentaje actual", "current percent",
            "Porcentaje actual del intento (0 a 100).",
            "Current attempt percentage (0 to 100).",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.best_percent", BlockCategory::Sensor, BlockShape::Reporter,
            "mejor porcentaje", "level best percent",
            "Mejor porcentaje normal guardado en el nivel actual.",
            "Saved normal-mode best percentage on the current level.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_new_best", BlockCategory::Sensor, BlockShape::Boolean,
            "superando record", "is beating record",
            "Verdadero si el porcentaje actual supera el record normal.",
            "True if current percent exceeds saved normal best.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.attempts", BlockCategory::Sensor, BlockShape::Reporter,
            "intento actual", "current attempt",
            "Numero de intento actual en el nivel.",
            "Current attempt counter in the level.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.deaths_session", BlockCategory::Sensor, BlockShape::Reporter,
            "muertes de sesion", "session deaths",
            "Total de muertes acumuladas en esta sesion de GD.",
            "Total player deaths in this GD session.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_practice", BlockCategory::Sensor, BlockShape::Boolean,
            "esta en practica", "is in practice",
            "Verdadero si el nivel esta en Practice Mode.",
            "True if currently in Practice Mode.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.gamemode", BlockCategory::Sensor, BlockShape::Reporter,
            "gamemode actual", "current gamemode",
            "cube, ship, ball, ufo, wave, robot, spider o swing.",
            "cube, ship, ball, ufo, wave, robot, spider, or swing.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_mini", BlockCategory::Sensor, BlockShape::Boolean,
            "esta en modo mini", "is mini mode",
            "Verdadero si el jugador esta en tamano mini.",
            "True if the player is currently mini.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_dual", BlockCategory::Sensor, BlockShape::Boolean,
            "esta en modo dual", "is dual mode",
            "Verdadero si el modo dual esta activo.",
            "True if dual mode is active.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_upside_down", BlockCategory::Sensor, BlockShape::Boolean,
            "gravedad invertida", "is upside down",
            "Verdadero si el jugador tiene gravedad invertida.",
            "True if player gravity is flipped.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.level_name", BlockCategory::Sensor, BlockShape::Reporter,
            "nombre del nivel", "level name",
            "Nombre del nivel actual.",
            "Current level title.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.level_id", BlockCategory::Sensor, BlockShape::Reporter,
            "ID del nivel", "level ID",
            "ID numerico del nivel actual.",
            "Current numeric level ID.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.level_stars", BlockCategory::Sensor, BlockShape::Reporter,
            "estrellas del nivel", "level stars",
            "Estrellas o moons del nivel actual.",
            "Star/moon rating of the current level.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_demon", BlockCategory::Sensor, BlockShape::Boolean,
            "es nivel Demon", "is Demon level",
            "Verdadero si el nivel actual es Demon.",
            "True if current level is a Demon.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.is_platformer", BlockCategory::Sensor, BlockShape::Boolean,
            "es Platformer", "is Platformer",
            "Verdadero si el nivel actual es modo Platformer.",
            "True if current level is Platformer mode.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.player_x", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion X jugador", "player X position",
            "Coordenada X del jugador.",
            "Player X coordinate.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.player_y", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion Y jugador", "player Y position",
            "Coordenada Y del jugador.",
            "Player Y coordinate.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.player_vel_y", BlockCategory::Sensor, BlockShape::Reporter,
            "velocidad Y jugador", "player Y velocity",
            "Velocidad vertical actual del jugador.",
            "Player current vertical velocity.",
            CAP_GAMEPLAY_READ, EVT_NONE, false, {}
        },
        {
            "sensor.mouse_x", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion X raton", "mouse X position",
            "Coordenada X del cursor en pantalla.",
            "Mouse X coordinate in Cocos units.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.mouse_y", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion Y raton", "mouse Y position",
            "Coordenada Y del cursor en pantalla.",
            "Mouse Y coordinate in Cocos units.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.win_width", BlockCategory::Sensor, BlockShape::Reporter,
            "ancho de pantalla", "screen width",
            "Ancho logico actual de la ventana de GD.",
            "Current logical GD viewport width.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.win_height", BlockCategory::Sensor, BlockShape::Reporter,
            "alto de pantalla", "screen height",
            "Alto logico actual de la ventana de GD.",
            "Current logical GD viewport height.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.node_exists", BlockCategory::Sensor, BlockShape::Boolean,
            "existe nodo GD", "GD node exists",
            "Verdadero si existe un nodo con ese ID en la capa actual.",
            "True if a node with this Node-ID exists in the active layer.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {{"node_id", "ID Nodo", "Node ID", ValueKind::Text, "main-title", {}}}
        },
        {
            "sensor.asset_x", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion X del asset", "asset X position",
            "Coordenada X actual de un asset creado por este mod.",
            "Current X position of a mod-owned asset.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {{"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}}}
        },
        {
            "sensor.asset_y", BlockCategory::Sensor, BlockShape::Reporter,
            "posicion Y del asset", "asset Y position",
            "Coordenada Y actual de un asset creado por este mod.",
            "Current Y position of a mod-owned asset.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {{"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}}}
        },
        {
            "sensor.fps", BlockCategory::Sensor, BlockShape::Reporter,
            "FPS actuales", "current FPS",
            "Fotogramas por segundo suavizados.",
            "Smoothed frames per second.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.time", BlockCategory::Sensor, BlockShape::Reporter,
            "tiempo del mod (s)", "mod uptime (s)",
            "Segundos transcurridos desde que se cargo el mod.",
            "Seconds elapsed since mod load.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.screen", BlockCategory::Sensor, BlockShape::Reporter,
            "pantalla actual", "current screen",
            "Nombre de la capa actual (MenuLayer, PlayLayer, etc.).",
            "Name of the active layer (MenuLayer, PlayLayer, etc.).",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.beat_energy", BlockCategory::Sensor, BlockShape::Reporter,
            "energia del beat", "beat energy",
            "Nivel de energia musical de 0.0 a 1.0.",
            "Music beat energy from 0.0 to 1.0.",
            CAP_VISUAL_FX, EVT_NONE, false, {}
        },
        {
            "sensor.username", BlockCategory::Sensor, BlockShape::Reporter,
            "nombre de jugador", "player username",
            "Nombre de la cuenta actual de GD.",
            "Current GD account username.",
            CAP_NONE, EVT_NONE, false, {}
        },

        // ── UI & HUD ─────────────────────────────────────────────────────────
        {
            "ui.notify", BlockCategory::UI, BlockShape::Command,
            "Mostrar notificacion", "Show notification",
            "Muestra un toast de Paimbnails en pantalla.",
            "Shows a Paimbnails toast notification.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Hola desde Paimon Mods!", {}},
                {"style", "Estilo", "Style", ValueKind::Choice, "info", {"info", "success", "warning", "error"}}
            }
        },
        {
            "ui.banner", BlockCategory::UI, BlockShape::Command,
            "Banner cinematografico", "Cinematic banner",
            "Muestra un banner animado en la parte superior con titulo y subtitulo.",
            "Slides in an animated top banner with title and subtitle.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"title", "Titulo", "Title", ValueKind::Text, "NEW BEST!", {}},
                {"subtitle", "Subtitulo", "Subtitle", ValueKind::Text, "Sigue asi!", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "2.2", {}}
            }
        },
        {
            "ui.hud_text", BlockCategory::UI, BlockShape::Command,
            "Texto HUD", "Set HUD text",
            "Crea o actualiza una etiqueta HUD flotante (se limpia al desactivar).",
            "Creates or updates a floating HUD label (auto-cleaned on unload).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"id", "ID", "ID", ValueKind::Text, "hud_main", {}},
                {"text", "Texto", "Text", ValueKind::Text, "Paimon HUD", {}},
                {"anchor", "Posicion", "Position", ValueKind::Choice, "top-left", {"top-left", "top-center", "top-right", "bottom-left", "bottom-center", "bottom-right"}},
                {"color", "Color", "Color", ValueKind::Color, "#FFFFFF", {}},
                {"scale", "Escala", "Scale", ValueKind::Number, "0.45", {}}
            }
        },
        {
            "ui.hud_bar", BlockCategory::UI, BlockShape::Command,
            "Barra HUD visual", "Set HUD progress bar",
            "Crea o actualiza una barra de progreso visual flotante en pantalla.",
            "Creates or updates a floating visual progress bar on screen.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"id", "ID", "ID", ValueKind::Text, "bar_main", {}},
                {"label", "Etiqueta", "Label", ValueKind::Text, "Progreso", {}},
                {"value", "Valor", "Value", ValueKind::Number, "50", {}},
                {"max", "Maximo", "Max", ValueKind::Number, "100", {}},
                {"anchor", "Posicion", "Position", ValueKind::Choice, "top-center", {"top-left", "top-center", "top-right", "bottom-left", "bottom-center", "bottom-right"}},
                {"color", "Color", "Color", ValueKind::Color, "#55F2FF", {}}
            }
        },
        {
            "ui.hud_animate", BlockCategory::UI, BlockShape::Command,
            "Animar elemento HUD", "Animate HUD element",
            "Dispara una animacion (pulse, bounce, shake) sobre un texto HUD del mod.",
            "Triggers an animation (pulse, bounce, shake) on a mod HUD text.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"id", "ID", "ID", ValueKind::Text, "hud_main", {}},
                {"anim", "Animacion", "Animation", ValueKind::Choice, "pulse", {"pulse", "bounce", "shake"}}
            }
        },
        {
            "ui.hud_remove", BlockCategory::UI, BlockShape::Command,
            "Ocultar HUD", "Remove HUD element",
            "Elimina un texto o barra HUD creado por este mod.",
            "Removes a HUD label or bar owned by this mod.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {{"id", "ID", "ID", ValueKind::Text, "hud_main", {}}}
        },
        {
            "ui.menu_button", BlockCategory::UI, BlockShape::Command,
            "Anadir boton en Menu", "Add Menu button",
            "Coloca un boton seguro en MenuLayer, PauseLayer o GJGarageLayer.",
            "Places a safe button in MenuLayer, PauseLayer, or GJGarageLayer.",
            CAP_UI_MENU_BUTTON, EVT_NONE, false,
            {
                {"button_id", "ID Boton", "Button ID", ValueKind::Text, "my_btn", {}},
                {"label", "Etiqueta", "Label", ValueKind::Text, "Mi Mod", {}},
                {"layer", "Pantalla", "Screen", ValueKind::Choice, "MenuLayer", {"MenuLayer", "PauseLayer", "GJGarageLayer", "CreatorLayer"}}
            }
        },
        {
            "ui.hud_opacity", BlockCategory::UI, BlockShape::Command,
            "Opacidad HUD del nivel", "Set level HUD opacity",
            "Ajusta la opacidad del porcentaje/barra de progreso (reversible en caliente).",
            "Adjusts level progress/HUD opacity (hot-reversible).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {{"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "1.0", {}}}
        },
        {
            "ui.alert", BlockCategory::UI, BlockShape::Command,
            "Mostrar popup alerta", "Show alert popup",
            "Abre una ventana FLAlertLayer (limitado a 1 cada 3s anti-spam).",
            "Opens a clean FLAlertLayer (rate-limited to 1 per 3s).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"title", "Titulo", "Title", ValueKind::Text, "Paimon Mod", {}},
                {"message", "Mensaje", "Message", ValueKind::Text, "Mensaje del mod!", {}}
            }
        },

        // ── Visual & FX ──────────────────────────────────────────────────────
        {
            "visual.screen_tint", BlockCategory::Visual, BlockShape::Command,
            "Tinte de pantalla", "Screen tint",
            "Aplica un tinte suave en capa con duracion (0 = persistente hasta limpiar).",
            "Applies a layered screen tint for duration seconds (0 = persistent until cleared).",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#FF3366", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "0.25", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.4", {}}
            }
        },
        {
            "visual.flash", BlockCategory::Visual, BlockShape::Command,
            "Destello rapido (Flash)", "Screen flash",
            "Destello instantaneo que se desvanece suavemente.",
            "Instant bright flash that smoothly fades out.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#FFFFFF", {}},
                {"opacity", "Opacidad (0..0.85)", "Opacity (0..0.85)", ValueKind::Number, "0.55", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.35", {}}
            }
        },
        {
            "visual.camera_shake", BlockCategory::Visual, BlockShape::Command,
            "Sacudir camara", "Shake camera",
            "Sacude suavemente la escena activa.",
            "Shakes the active scene.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"intensity", "Fuerza (1..20)", "Strength (1..20)", ValueKind::Number, "6", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "visual.camera_zoom", BlockCategory::Visual, BlockShape::Command,
            "Zoom de camara suave", "Smooth camera zoom",
            "Hace zoom suave sobre la escena (0.75..1.45) y vuelve a 1.0 automaticamente.",
            "Smoothly zooms the active scene (0.75..1.45) and restores 1.0 automatically.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"zoom", "Zoom (0.75..1.45)", "Zoom (0.75..1.45)", ValueKind::Number, "1.08", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.45", {}}
            }
        },
        {
            "visual.shader_fx", BlockCategory::Visual, BlockShape::Command,
            "Efecto visual / Shader", "Visual shader FX",
            "Dispara un pulso visual (glitch, bloom, pulse, vignette, chromatic, neon).",
            "Triggers a visual FX pulse (glitch, bloom, pulse, vignette, chromatic, neon).",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"effect", "Efecto", "Effect", ValueKind::Choice, "glitch", {"glitch", "bloom", "pulse", "vignette", "chromatic", "neon", "clear"}},
                {"intensity", "Intensidad (0..1)", "Intensity (0..1)", ValueKind::Number, "0.65", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.45", {}}
            }
        },
        {
            "visual.particles", BlockCategory::Visual, BlockShape::Command,
            "Explosion de particulas", "Particle burst",
            "Emite particulas visuales (confetti, sparks, stars, hearts, snow).",
            "Spawns a clean self-cleaning particle burst (confetti, sparks, stars, hearts, snow).",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"preset", "Tipo", "Preset", ValueKind::Choice, "confetti", {"confetti", "sparks", "stars", "hearts", "snow"}},
                {"count", "Cantidad (6..50)", "Count (6..50)", ValueKind::Number, "24", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}}
            }
        },
        {
            "visual.rainbow_hud", BlockCategory::Visual, BlockShape::Command,
            "HUD Arcoiris animado", "Rainbow animated HUD",
            "Cicla colores RGB suavemente sobre el porcentaje del nivel.",
            "Smoothly cycles RGB rainbow colors on the level percentage label.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"enabled", "Activo", "Enabled", ValueKind::Choice, "true", {"true", "false"}},
                {"speed", "Velocidad (0.5..5)", "Speed (0.5..5)", ValueKind::Number, "1.8", {}}
            }
        },
        {
            "visual.clear_fx", BlockCategory::Visual, BlockShape::Command,
            "Limpiar efectos visuales", "Clear visual FX",
            "Revierte todos los tintes, zoom y efectos visuales de este mod.",
            "Clears all tints, zoom, and visual effects owned by this mod.",
            CAP_VISUAL_FX, EVT_NONE, false, {}
        },

        // ── Audio ────────────────────────────────────────────────────────────
        {
            "audio.play_sfx", BlockCategory::Audio, BlockShape::Command,
            "Reproducir sonido SFX", "Play SFX sound",
            "Reproduce un sonido del juego con volumen y pitch.",
            "Plays a built-in GD sound with volume and pitch.",
            CAP_AUDIO_PLAY, EVT_NONE, false,
            {
                {"sound", "Sonido", "Sound", ValueKind::Choice, "explode_11.ogg", {"explode_11.ogg", "playSound_01.ogg", "chestClick.ogg", "achievement_01.ogg", "quitSound_01.ogg", "gold01.ogg", "crystal01.ogg", "secretKey.ogg", "chestOpen01.ogg"}},
                {"volume", "Volumen (0..1)", "Volume (0..1)", ValueKind::Number, "0.8", {}},
                {"pitch", "Pitch (0.5..2)", "Pitch (0.5..2)", ValueKind::Number, "1.0", {}}
            }
        },
        {
            "audio.music_volume", BlockCategory::Audio, BlockShape::Command,
            "Volumen de musica (temporal)", "Music volume (temporary)",
            "Modifica el volumen de musica (se restaura automaticamente al quitar el mod).",
            "Overrides music volume (automatically restored on mod unload).",
            CAP_AUDIO_MIX, EVT_NONE, false,
            {{"volume", "Volumen (0..1)", "Volume (0..1)", ValueKind::Number, "0.6", {}}}
        },
        {
            "audio.sfx_volume", BlockCategory::Audio, BlockShape::Command,
            "Volumen de SFX (temporal)", "SFX volume (temporary)",
            "Modifica el volumen de SFX (se restaura automaticamente al quitar el mod).",
            "Overrides SFX volume (automatically restored on mod unload).",
            CAP_AUDIO_MIX, EVT_NONE, false,
            {{"volume", "Volumen (0..1)", "Volume (0..1)", ValueKind::Number, "0.8", {}}}
        },
        {
            "audio.music_pitch", BlockCategory::Audio, BlockShape::Command,
            "Pitch de musica", "Music pitch",
            "Cambia el tono/velocidad del canal de musica (0.5..2.0, reversible).",
            "Adjusts background music channel pitch (0.5..2.0, reversible).",
            CAP_AUDIO_MIX, EVT_NONE, false,
            {{"pitch", "Pitch (0.5..2.0)", "Pitch (0.5..2.0)", ValueKind::Number, "1.0", {}}}
        },
        {
            "audio.reset_mix", BlockCategory::Audio, BlockShape::Command,
            "Restaurar mezcla de audio", "Reset audio mix",
            "Devuelve volumen y pitch de este mod a tus valores originales.",
            "Restores volume and pitch overrides from this mod.",
            CAP_AUDIO_MIX, EVT_NONE, false, {}
        },

        // ── Control & Coroutines & Signals ───────────────────────────────────
        {
            "control.if", BlockCategory::Control, BlockShape::CBlock,
            "Si ... entonces / si no", "If ... then / else",
            "Ejecuta un bloque si la condicion es verdadera.",
            "Runs nested blocks when condition is true.",
            CAP_NONE, EVT_NONE, true,
            {{"condition", "Condicion", "Condition", ValueKind::Bool, "true", {}}}
        },
        {
            "control.repeat", BlockCategory::Control, BlockShape::CBlock,
            "Repetir N veces", "Repeat N times",
            "Repite el cuerpo hasta N veces (limitado por el watchdog).",
            "Repeats body N times (guarded by watchdog).",
            CAP_NONE, EVT_NONE, false,
            {{"count", "Veces", "Count", ValueKind::Number, "3", {}}}
        },
        {
            "control.while_bounded", BlockCategory::Control, BlockShape::CBlock,
            "Mientras <cond> (seguro)", "While <cond> (bounded)",
            "Bucle condicional seguro con limite maximo de 64 iteraciones.",
            "Safe conditional loop capped at 64 iterations.",
            CAP_NONE, EVT_NONE, false,
            {
                {"condition", "Condicion", "Condition", ValueKind::Bool, "false", {}},
                {"max_iter", "Max pasos (1..64)", "Max steps (1..64)", ValueKind::Number, "32", {}}
            }
        },
        {
            "control.wait", BlockCategory::Control, BlockShape::Command,
            "Esperar segundos", "Wait seconds",
            "Pausa esta corutina N segundos sin congelar el juego.",
            "Yields this coroutine for N seconds without blocking the game.",
            CAP_NONE, EVT_NONE, false,
            {{"seconds", "Segundos", "Seconds", ValueKind::Number, "0.5", {}}}
        },
        {
            "control.broadcast", BlockCategory::Control, BlockShape::Command,
            "Enviar senal personalizada", "Broadcast custom signal",
            "Dispara todos los bloques 'Al recibir senal' con el mismo nombre.",
            "Triggers all 'When receiving signal' handlers with the matching name.",
            CAP_NONE, EVT_NONE, false,
            {{"signal", "Senal", "Signal", ValueKind::Text, "mi_senal", {}}}
        },

        // ── Logic & Math & Text (Expressions) ────────────────────────────────
        {
            "logic.compare", BlockCategory::Logic, BlockShape::Boolean,
            "Comparar (A op B)", "Compare (A op B)",
            "Compara dos valores (==, !=, >, >=, <, <=).",
            "Compares two values (==, !=, >, >=, <, <=).",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Any, "0", {}},
                {"op", "Op", "Op", ValueKind::Choice, ">=", {"==", "!=", ">", ">=", "<", "<="}},
                {"b", "B", "B", ValueKind::Any, "50", {}}
            }
        },
        {
            "logic.and", BlockCategory::Logic, BlockShape::Boolean,
            "A y B", "A and B",
            "Verdadero si ambas condiciones son verdaderas.",
            "True if both conditions are true.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Bool, "true", {}},
                {"b", "B", "B", ValueKind::Bool, "true", {}}
            }
        },
        {
            "logic.or", BlockCategory::Logic, BlockShape::Boolean,
            "A o B", "A or B",
            "Verdadero si al menos una condicion es verdadera.",
            "True if either condition is true.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Bool, "true", {}},
                {"b", "B", "B", ValueKind::Bool, "false", {}}
            }
        },
        {
            "logic.not", BlockCategory::Logic, BlockShape::Boolean,
            "No A", "Not A",
            "Invierte un valor booleano.",
            "Negates a boolean condition.",
            CAP_NONE, EVT_NONE, false,
            {{"a", "A", "A", ValueKind::Bool, "false", {}}}
        },
        {
            "math.op", BlockCategory::Math, BlockShape::Reporter,
            "Operacion (A op B)", "Math (A op B)",
            "Suma, resta, multiplica, divide, modulo, min, max o potencia.",
            "Add, sub, mul, div, mod, min, max, or power.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Number, "1", {}},
                {"op", "Op", "Op", ValueKind::Choice, "+", {"+", "-", "*", "/", "%", "min", "max", "pow"}},
                {"b", "B", "B", ValueKind::Number, "1", {}}
            }
        },
        {
            "math.unary", BlockCategory::Math, BlockShape::Reporter,
            "Funcion (sin/cos/abs/round/floor)", "Math fn (sin/cos/abs/round/floor)",
            "Aplica una funcion matematica a un numero.",
            "Applies a math function to a number.",
            CAP_NONE, EVT_NONE, false,
            {
                {"fn", "Funcion", "Function", ValueKind::Choice, "round", {"sin", "cos", "abs", "round", "floor", "sqrt"}},
                {"x", "Valor", "Value", ValueKind::Number, "0", {}}
            }
        },
        {
            "math.lerp", BlockCategory::Math, BlockShape::Reporter,
            "Interpolar (lerp)", "Interpolate (lerp)",
            "Interpola linealmente de A a B segun factor T (0..1).",
            "Linearly interpolates from A to B by factor T (0..1).",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Number, "0", {}},
                {"b", "B", "B", ValueKind::Number, "100", {}},
                {"t", "T (0..1)", "T (0..1)", ValueKind::Number, "0.5", {}}
            }
        },
        {
            "math.clamp", BlockCategory::Math, BlockShape::Reporter,
            "Limitar valor", "Clamp value",
            "Mantiene un valor entre minimo y maximo.",
            "Clamps a value between min and max.",
            CAP_NONE, EVT_NONE, false,
            {
                {"x", "Valor", "Value", ValueKind::Number, "0.5", {}},
                {"min", "Min", "Min", ValueKind::Number, "0", {}},
                {"max", "Max", "Max", ValueKind::Number, "1", {}}
            }
        },
        {
            "math.random", BlockCategory::Math, BlockShape::Reporter,
            "Aleatorio entre", "Random between",
            "Numero aleatorio entre min y max.",
            "Random number between min and max.",
            CAP_NONE, EVT_NONE, false,
            {
                {"min", "Min", "Min", ValueKind::Number, "0", {}},
                {"max", "Max", "Max", ValueKind::Number, "100", {}}
            }
        },
        {
            "text.concat", BlockCategory::Text, BlockShape::Reporter,
            "Unir texto", "Join text",
            "Concatena dos textos o numeros.",
            "Joins two text or number values.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "Texto A", "Text A", ValueKind::Text, "Porcentaje: ", {}},
                {"b", "Texto B", "Text B", ValueKind::Text, "100%", {}}
            }
        },
        {
            "text.contains", BlockCategory::Text, BlockShape::Boolean,
            "Texto contiene", "Text contains",
            "Verdadero si texto A contiene subcadena B.",
            "True if text A contains substring B.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Stereo Madness", {}},
                {"needle", "Buscar", "Find", ValueKind::Text, "Madness", {}}
            }
        },
        {
            "text.case", BlockCategory::Text, BlockShape::Reporter,
            "Mayusculas / Minusculas", "Upper / Lower case",
            "Convierte un texto a MAYUSCULAS o minusculas.",
            "Converts text to UPPERCASE or lowercase.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "hola", {}},
                {"mode", "Modo", "Mode", ValueKind::Choice, "upper", {"upper", "lower"}}
            }
        },
        {
            "text.length", BlockCategory::Text, BlockShape::Reporter,
            "Largo del texto", "Text length",
            "Numero de caracteres de un texto.",
            "Character length of a string.",
            CAP_NONE, EVT_NONE, false,
            {{"text", "Texto", "Text", ValueKind::Text, "Paimbnails", {}}}
        },
        {
            "text.replace", BlockCategory::Text, BlockShape::Reporter,
            "Reemplazar en texto", "Replace in text",
            "Reemplaza subcadenas dentro de un texto.",
            "Replaces occurrences of a substring in text.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Hola GD", {}},
                {"from", "Buscar", "Find", ValueKind::Text, "GD", {}},
                {"to", "Por", "With", ValueKind::Text, "Paimbnails", {}}
            }
        },
        {
            "text.format_time", BlockCategory::Text, BlockShape::Reporter,
            "Formatear tiempo (MM:SS)", "Format time (MM:SS)",
            "Convierte segundos en formato reloj MM:SS.cc.",
            "Formats seconds as MM:SS.cc clock text.",
            CAP_NONE, EVT_NONE, false,
            {{"seconds", "Segundos", "Seconds", ValueKind::Number, "65.4", {}}}
        },

        // ── Data, Lists & Persistent Storage ─────────────────────────────────
        {
            "data.set_var", BlockCategory::Data, BlockShape::Command,
            "Establecer variable", "Set variable",
            "Guarda un valor en una variable local de la sesion del mod.",
            "Stores a value in a local mod variable.",
            CAP_NONE, EVT_NONE, false,
            {
                {"name", "Nombre", "Name", ValueKind::Text, "contador", {}},
                {"value", "Valor", "Value", ValueKind::Any, "0", {}}
            }
        },
        {
            "data.inc_var", BlockCategory::Data, BlockShape::Command,
            "Sumar a variable", "Add to variable",
            "Incrementa (o resta) una variable numerica local.",
            "Adds delta to a local numeric variable.",
            CAP_NONE, EVT_NONE, false,
            {
                {"name", "Nombre", "Name", ValueKind::Text, "contador", {}},
                {"delta", "Cantidad", "Delta", ValueKind::Number, "1", {}}
            }
        },
        {
            "data.toggle_var", BlockCategory::Data, BlockShape::Command,
            "Alternar variable (ON/OFF)", "Toggle boolean variable",
            "Invierte una variable booleana entre true y false.",
            "Flips a boolean variable between true and false.",
            CAP_NONE, EVT_NONE, false,
            {{"name", "Nombre", "Name", ValueKind::Text, "activo", {}}}
        },
        {
            "data.get_var", BlockCategory::Data, BlockShape::Reporter,
            "Leer variable", "Get variable",
            "Obtiene el valor de una variable local.",
            "Reads a local variable.",
            CAP_NONE, EVT_NONE, false,
            {{"name", "Nombre", "Name", ValueKind::Text, "contador", {}}}
        },
        {
            "data.list_push", BlockCategory::Data, BlockShape::Command,
            "Anadir a lista", "Push to list",
            "Agrega un elemento al final de una lista local (max 256).",
            "Appends a value to a local list (max 256 items).",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"value", "Valor", "Value", ValueKind::Any, "item", {}}
            }
        },
        {
            "data.list_get", BlockCategory::Data, BlockShape::Reporter,
            "Leer elemento de lista", "Get list item",
            "Obtiene el elemento en el indice (0..N-1) de una lista.",
            "Gets the element at index (0..N-1) of a list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"index", "Indice", "Index", ValueKind::Number, "0", {}}
            }
        },
        {
            "data.list_len", BlockCategory::Data, BlockShape::Reporter,
            "Tamano de lista", "List length",
            "Devuelve cuantos elementos tiene una lista.",
            "Returns the number of items in a list.",
            CAP_NONE, EVT_NONE, false,
            {{"list", "Lista", "List", ValueKind::Text, "items", {}}}
        },
        {
            "data.list_clear", BlockCategory::Data, BlockShape::Command,
            "Vaciar lista", "Clear list",
            "Elimina todos los elementos de una lista local.",
            "Clears all items from a local list.",
            CAP_NONE, EVT_NONE, false,
            {{"list", "Lista", "List", ValueKind::Text, "items", {}}}
        },
        {
            "data.get_setting", BlockCategory::Data, BlockShape::Reporter,
            "Leer ajuste del mod", "Get mod setting",
            "Lee un ajuste configurable expuesto por este mod.",
            "Reads a user-configurable setting declared by this mod.",
            CAP_NONE, EVT_NONE, false,
            {{"key", "Clave ajuste", "Setting key", ValueKind::Text, "umbral_pct", {}}}
        },
        {
            "data.save_persist", BlockCategory::Data, BlockShape::Command,
            "Guardar dato persistente", "Save persistent data",
            "Guarda un dato aislado para este mod (max 64KB).",
            "Saves namespaced persistent data for this mod (max 64KB).",
            CAP_STORAGE_LOCAL, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "total_deaths", {}},
                {"value", "Valor", "Value", ValueKind::Any, "0", {}}
            }
        },
        {
            "data.load_persist", BlockCategory::Data, BlockShape::Reporter,
            "Cargar dato persistente", "Load persistent data",
            "Lee un dato persistente guardado por este mod.",
            "Reads persistent data saved by this mod.",
            CAP_STORAGE_LOCAL, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "total_deaths", {}},
                {"fallback", "Por defecto", "Default", ValueKind::Any, "0", {}}
            }
        },

        // ── Gameplay Sandbox (SAFE MODE AUTOMATICALLY ENFORCED!) ─────────────
        {
            "gameplay.set_timescale", BlockCategory::Gameplay, BlockShape::Command,
            "Velocidad del juego (Safe Mode)", "Game speed (Safe Mode)",
            "Cambia la velocidad del tiempo (0.25x..2.5x). Activa Safe Mode automatico.",
            "Changes game time scale (0.25x..2.5x). Automatically enables Safe Mode.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false,
            {{"scale", "Velocidad (0.25..2.5)", "Speed (0.25..2.5)", ValueKind::Number, "1.0", {}}}
        },
        {
            "gameplay.set_player_scale", BlockCategory::Gameplay, BlockShape::Command,
            "Escala del jugador (Safe Mode)", "Player scale (Safe Mode)",
            "Cambia el tamano visual/fisico del jugador (0.4..2.2). Activa Safe Mode.",
            "Changes player scale (0.4..2.2). Automatically enables Safe Mode.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false,
            {{"scale", "Escala (0.4..2.2)", "Scale (0.4..2.2)", ValueKind::Number, "1.0", {}}}
        },
        {
            "gameplay.set_gravity_mult", BlockCategory::Gameplay, BlockShape::Command,
            "Gravedad custom (Safe Mode)", "Custom gravity (Safe Mode)",
            "Multiplica la gravedad en el nivel (0.3..2.5). Activa Safe Mode.",
            "Multiplies level gravity (0.3..2.5). Automatically enables Safe Mode.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false,
            {{"mult", "Multiplicador (0.3..2.5)", "Multiplier (0.3..2.5)", ValueKind::Number, "0.65", {}}}
        },
        {
            "gameplay.set_player_tint", BlockCategory::Gameplay, BlockShape::Command,
            "Tinte del jugador (Safe Mode)", "Player color tint (Safe Mode)",
            "Tine el icono del jugador en vivo durante la partida. Activa Safe Mode.",
            "Tints the player icon live during gameplay. Automatically enables Safe Mode.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false,
            {{"color", "Color", "Color", ValueKind::Color, "#55FFFF", {}}}
        },
        {
            "gameplay.set_player_opacity", BlockCategory::Gameplay, BlockShape::Command,
            "Opacidad del jugador (Safe Mode)", "Player opacity (Safe Mode)",
            "Cambia visibilidad del jugador (0.1..1.0, modo fantasma). Activa Safe Mode.",
            "Sets player visibility (0.1..1.0, ghost mode). Automatically enables Safe Mode.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false,
            {{"opacity", "Opacidad (0.1..1.0)", "Opacity (0.1..1.0)", ValueKind::Number, "0.45", {}}}
        },
        {
            "gameplay.reset_sandbox", BlockCategory::Gameplay, BlockShape::Command,
            "Restaurar fisicas Sandbox", "Reset Sandbox physics",
            "Restaura velocidad, escala, gravedad y color de este mod.",
            "Restores speed, scale, gravity, and tint overrides from this mod.",
            CAP_GAMEPLAY_SANDBOX, EVT_NONE, false, {}
        },

        // ── Paimbnails Ecosystem ─────────────────────────────────────────────
        {
            "paimon.pet_react", BlockCategory::Paimbnails, BlockShape::Command,
            "Reaccion de Mascota Paimon", "Paimon Pet reaction",
            "Hace reaccionar a tu mascota en pantalla (happy, jump, shock, spin, wave, love, celebrate).",
            "Triggers an animation on your on-screen pet (happy, jump, shock, spin, wave, love, celebrate).",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {{"mood", "Reaccion", "Reaction", ValueKind::Choice, "jump", {"jump", "happy", "shock", "spin", "wave", "love", "celebrate"}}}
        },
        {
            "paimon.pet_say", BlockCategory::Paimbnails, BlockShape::Command,
            "Mascota Paimon dice", "Paimon Pet says",
            "Muestra un globo de dialogo en tu mascota Paimon en pantalla.",
            "Shows a speech bubble on your on-screen Paimon Pet.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {{"text", "Dialogo", "Speech", ValueKind::Text, "Vamos!! Tu puedes!", {}}}
        },
        {
            "paimon.copy_clipboard", BlockCategory::Paimbnails, BlockShape::Command,
            "Copiar al portapapeles", "Copy to clipboard",
            "Copia texto al portapapeles (con proteccion anti-spam).",
            "Copies text to clipboard (rate-limited).",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {{"text", "Texto", "Text", ValueKind::Text, "GG!", {}}}
        },
        {
            "paimon.open_hub_tab", BlockCategory::Paimbnails, BlockShape::Command,
            "Abrir pestana de Paimon Hub", "Open Paimon Hub tab",
            "Navega directamente a Home, Forum, Ideas o Mods.",
            "Navigates directly to Home, Forum, Ideas, or Mods.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {{"tab", "Pestana", "Tab", ValueKind::Choice, "mods", {"home", "forum", "ideas", "mods"}}}
        },
        {
            "paimon.log", BlockCategory::Paimbnails, BlockShape::Command,
            "Escribir en consola del mod", "Log to mod console",
            "Envia un mensaje de depuracion al inspector de PaiForge.",
            "Prints a debug message to the PaiForge live console.",
            CAP_NONE, EVT_NONE, false,
            {{"message", "Mensaje", "Message", ValueKind::Text, "Debug tick", {}}}
        },

        // ── Extended Scene, UI, FX, Math, Text, Lists & Sensors (Pass 4 -> 150 blocks) ──
        {
            "asset.move_by", BlockCategory::Scene, BlockShape::Command,
            "Desplazar Asset o Grupo (dX, dY)", "Move Asset/Group By (dX, dY)",
            "Mueve un asset o grupo entero relativamente (dx, dy) en segundos.",
            "Moves an asset or group relatively by (dx, dy) over duration seconds.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"dx", "Delta X", "Delta X", ValueKind::Number, "24", {}},
                {"dy", "Delta Y", "Delta Y", ValueKind::Number, "0", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "asset.set_z", BlockCategory::Scene, BlockShape::Command,
            "Cambiar Capa Z de Asset/Grupo", "Set Asset/Group Z-Order",
            "Sube o baja el orden de dibujado (Z-Order) de un asset o grupo.",
            "Updates Z-order depth of an asset or group live.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"z_order", "Capa Z (-50..900)", "Z-Order (-50..900)", ValueKind::Number, "80", {}}
            }
        },
        {
            "asset.set_sprite", BlockCategory::Scene, BlockShape::Command,
            "Cambiar Sprite/PNG de Asset", "Swap Asset Sprite/PNG",
            "Cambia en vivo la imagen de un asset ya creado (GD, Geode o custom:).",
            "Hot-swaps the sprite or custom PNG of an existing spawned asset.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}},
                {"sprite", "Nuevo Sprite / custom:", "New Sprite / custom:", ValueKind::Text, "GJ_diamondsIcon_001.png", {}}
            }
        },
        {
            "asset.label", BlockCategory::Scene, BlockShape::Command,
            "Texto flotante en Escena (X, Y)", "Scene Text Label (X, Y)",
            "Coloca o actualiza un texto en coordenadas exactas (X,Y) de cualquier layer.",
            "Places or updates a custom text label at exact (X,Y) coordinates on a layer.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"id", "ID Etiqueta", "Label ID", ValueKind::Text, "label_1", {}},
                {"text", "Texto", "Text", ValueKind::Text, "Hola GD!", {}},
                {"layer", "Layer destino", "Target layer", ValueKind::Choice, "MenuLayer", {"MenuLayer", "CreatorLayer", "GJGarageLayer", "LevelSearchLayer", "LevelSelectLayer", "PlayLayer", "Any"}},
                {"x", "Pos X", "Pos X", ValueKind::Number, "284", {}},
                {"y", "Pos Y", "Pos Y", ValueKind::Number, "260", {}},
                {"scale", "Escala", "Scale", ValueKind::Number, "0.55", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}},
                {"font", "Fuente", "Font", ValueKind::Choice, "goldFont.fnt", {"goldFont.fnt", "bigFont.fnt", "chatFont.fnt"}}
            }
        },
        {
            "ui.floating_text", BlockCategory::UI, BlockShape::Command,
            "Texto emergente animado (+1/GG)", "Pop-up Floating Text (+1/GG)",
            "Lanza un texto que sube y se desvanece suavemente en (X,Y).",
            "Spawns an animated floating text that rises and fades out at (X,Y).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "+1 CLUTCH!", {}},
                {"x", "Pos X", "Pos X", ValueKind::Number, "284", {}},
                {"y", "Pos Y", "Pos Y", ValueKind::Number, "170", {}},
                {"color", "Color", "Color", ValueKind::Color, "#66FF99", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "1.1", {}}
            }
        },
        {
            "ui.progress_toast", BlockCategory::UI, BlockShape::Command,
            "Aviso con Progreso (%)", "Progress Toast (%)",
            "Muestra una notificacion rapida con titulo y porcentaje formateado.",
            "Shows a crisp notification formatted with a title and percentage value.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"title", "Titulo", "Title", ValueKind::Text, "Progreso", {}},
                {"value", "Valor", "Value", ValueKind::Number, "50", {}},
                {"max", "Maximo", "Max", ValueKind::Number, "100", {}}
            }
        },
        {
            "ui.clear_huds", BlockCategory::UI, BlockShape::Command,
            "Limpiar todos mis HUDs", "Clear all my HUDs",
            "Elimina de golpe todos los textos y barras HUD creados por este mod.",
            "Removes all HUD labels and bars owned by this mod at once.",
            CAP_UI_OVERLAY, EVT_NONE, false, {}
        },
        {
            "visual.vignette_pulse", BlockCategory::Visual, BlockShape::Command,
            "Pulso de Vineta Cinematica", "Cinematic Vignette Pulse",
            "Aplica un pulso suave de vineta de color en la pantalla.",
            "Pulses a colored cinematic vignette overlay across the screen.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#1E0F38", {}},
                {"intensity", "Intensidad (0..1)", "Intensity (0..1)", ValueKind::Number, "0.65", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.55", {}}
            }
        },
        {
            "visual.chromatic_burst", BlockCategory::Visual, BlockShape::Command,
            "Estallido Cromatico", "Chromatic Burst FX",
            "Dispara un pulso corto de aberracion cromatica ideal para golpes o beats.",
            "Triggers a short chromatic aberration burst for hits or music beats.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"intensity", "Intensidad (0..1)", "Intensity (0..1)", ValueKind::Number, "0.75", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.35", {}}
            }
        },
        {
            "visual.confetti_at", BlockCategory::Visual, BlockShape::Command,
            "Particulas en posicion (X, Y)", "Spawn Particles at (X, Y)",
            "Lanza confeti, chispas o corazones en coordenadas exactas (ej. cursor).",
            "Spawns confetti, sparks, or hearts at exact (X, Y) coordinates.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"preset", "Tipo", "Preset", ValueKind::Choice, "confetti", {"confetti", "sparks", "hearts", "snow", "stars", "firework", "ring"}},
                {"x", "Pos X", "Pos X", ValueKind::Number, "284", {}},
                {"y", "Pos Y", "Pos Y", ValueKind::Number, "160", {}},
                {"count", "Cantidad (6..50)", "Count (6..50)", ValueKind::Number, "20", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}}
            }
        },
        {
            "control.cooldown_ready", BlockCategory::Control, BlockShape::Boolean,
            "cooldown listo?", "cooldown ready?",
            "Verdadero si pasaron N segundos desde el ultimo uso de este ID (evita spam).",
            "Returns true once every N seconds for the given cooldown ID.",
            CAP_NONE, EVT_NONE, false,
            {
                {"id", "ID Cooldown", "Cooldown ID", ValueKind::Text, "cd_1", {}},
                {"seconds", "Segundos", "Seconds", ValueKind::Number, "1.0", {}}
            }
        },
        {
            "math.distance", BlockCategory::Math, BlockShape::Reporter,
            "distancia entre (x1,y1) y (x2,y2)", "distance (x1,y1) to (x2,y2)",
            "Distancia euclidiana entre dos puntos 2D.",
            "Euclidean distance between two 2D points.",
            CAP_NONE, EVT_NONE, false,
            {
                {"x1", "X1", "X1", ValueKind::Number, "0", {}},
                {"y1", "Y1", "Y1", ValueKind::Number, "0", {}},
                {"x2", "X2", "X2", ValueKind::Number, "100", {}},
                {"y2", "Y2", "Y2", ValueKind::Number, "100", {}}
            }
        },
        {
            "math.sin_cos", BlockCategory::Math, BlockShape::Reporter,
            "seno / coseno en grados", "sin / cos (degrees)",
            "Calcula sin o cos de un angulo en grados (ideal para orbitas suaves).",
            "Computes sin or cos of an angle in degrees.",
            CAP_NONE, EVT_NONE, false,
            {
                {"fn", "Funcion", "Function", ValueKind::Choice, "sin", {"sin", "cos"}},
                {"deg", "Grados", "Degrees", ValueKind::Number, "90", {}}
            }
        },
        {
            "math.remap", BlockCategory::Math, BlockShape::Reporter,
            "remapear rango", "remap range",
            "Convierte un valor de [in_min..in_max] al rango [out_min..out_max].",
            "Maps a number from [in_min..in_max] into [out_min..out_max].",
            CAP_NONE, EVT_NONE, false,
            {
                {"x", "Valor", "Value", ValueKind::Number, "50", {}},
                {"in_min", "Min entrada", "In min", ValueKind::Number, "0", {}},
                {"in_max", "Max entrada", "In max", ValueKind::Number, "100", {}},
                {"out_min", "Min salida", "Out min", ValueKind::Number, "0.5", {}},
                {"out_max", "Max salida", "Out max", ValueKind::Number, "2.0", {}}
            }
        },
        {
            "text.split_get", BlockCategory::Text, BlockShape::Reporter,
            "dividir texto y obtener parte", "split text & get item",
            "Divide texto por separador y devuelve el elemento en indice N.",
            "Splits text by delimiter and returns item at index N.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "uno,dos,tres", {}},
                {"sep", "Separador", "Delimiter", ValueKind::Text, ",", {}},
                {"index", "Indice", "Index", ValueKind::Number, "0", {}}
            }
        },
        {
            "text.pad_zero", BlockCategory::Text, BlockShape::Reporter,
            "rellenar con ceros (007)", "zero-pad number (007)",
            "Formatea un entero con ceros a la izquierda hasta N digitos.",
            "Zero-pads an integer to a minimum character width.",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Numero", "Number", ValueKind::Number, "7", {}},
                {"width", "Ancho (1..12)", "Width (1..12)", ValueKind::Number, "3", {}}
            }
        },
        {
            "data.list_contains", BlockCategory::Data, BlockShape::Boolean,
            "lista contiene valor?", "list contains value?",
            "Verdadero si una lista local contiene el elemento buscado.",
            "True if a local list contains the given value.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"value", "Valor", "Value", ValueKind::Text, "A", {}}
            }
        },
        {
            "data.list_remove_at", BlockCategory::Data, BlockShape::Command,
            "Quitar elemento de Lista en Indice", "Remove List Item at Index",
            "Elimina el elemento en posicion N de una lista local.",
            "Removes the element at index N from a local list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"index", "Indice", "Index", ValueKind::Number, "0", {}}
            }
        },
        {
            "sensor.is_editor", BlockCategory::Sensor, BlockShape::Boolean,
            "esta en el editor", "is in level editor",
            "Verdadero si la pantalla activa es LevelEditorLayer.",
            "True if currently inside LevelEditorLayer.",
            CAP_NONE, EVT_NONE, false, {}
        },
        {
            "sensor.total_mods_active", BlockCategory::Sensor, BlockShape::Reporter,
            "mods activos en kernel", "active kernel mods",
            "Cantidad total de Paimon Mods activos actualmente en caliente.",
            "Total number of currently enabled hot-loaded Paimon Mods.",
            CAP_NONE, EVT_NONE, false, {}
        },
        // ── Pass 5: PaiForge node editor expansion ──
        {
            "event.scene_changed", BlockCategory::Event, BlockShape::Hat,
            "Al cambiar de pantalla", "When screen changes",
            "Se dispara cada vez que entras a una pantalla. Filtra por una pantalla o usa Any. El dato del evento es el nombre de la pantalla.",
            "Fires whenever a screen is entered. Filter by screen or use Any. The event data is the screen name.",
            CAP_NONE, EVT_SCENE_CHANGED, false,
            {
                {"screen", "Pantalla", "Screen", ValueKind::Choice, "Any", {"Any", "MenuLayer", "CreatorLayer", "GJGarageLayer", "LevelSearchLayer", "LevelSelectLayer", "LevelInfoLayer", "PlayLayer", "LevelEditorLayer", "Other"}}
            }
        },
        {
            "event.global_frame", BlockCategory::Event, BlockShape::Hat,
            "Cada frame (menus y nivel)", "Every frame (menus and level)",
            "Se ejecuta en cada frame en cualquier pantalla. Ideal para animaciones; mantenlo corto porque corre ~60+ veces por segundo.",
            "Runs every frame on any screen. Good for animations; keep it short because it runs 60+ times per second.",
            CAP_NONE, EVT_GLOBAL_FRAME, false,
            {}
        },
        {
            "event.timeout", BlockCategory::Event, BlockShape::Hat,
            "Tras X segundos (una vez)", "After X seconds (once)",
            "Se ejecuta una sola vez cuando pasan X segundos desde que el mod se cargo.",
            "Runs once, X seconds after the mod loads.",
            CAP_NONE, EVT_TIMEOUT, false,
            {
                {"seconds", "Segundos", "Seconds", ValueKind::Number, "2", {}}
            }
        },
        {
            "event.practice_toggled", BlockCategory::Event, BlockShape::Hat,
            "Al activar/quitar Practica", "When practice toggles",
            "Se dispara al entrar o salir de Practice Mode. El dato del evento es 1 (entra) o 0 (sale).",
            "Fires when entering or leaving Practice Mode. Event data is 1 (enter) or 0 (leave).",
            CAP_GAMEPLAY_READ, EVT_PRACTICE_TOGGLED, false,
            {}
        },
        {
            "event.attempt_started", BlockCategory::Event, BlockShape::Hat,
            "Al empezar cada intento", "When each attempt starts",
            "Se dispara al comenzar cada intento (tambien tras reiniciar). El dato del evento es el numero de intento.",
            "Fires at the start of each attempt (also after a restart). Event data is the attempt number.",
            CAP_GAMEPLAY_READ, EVT_ATTEMPT_STARTED, false,
            {}
        },
        {
            "event.thumbnail_loaded", BlockCategory::Event, BlockShape::Hat,
            "Al mostrarse una miniatura", "When a thumbnail shows",
            "Paimbnails: se dispara cuando se carga el fondo con la miniatura de un nivel. El dato del evento es el ID del nivel.",
            "Paimbnails: fires when a level thumbnail background loads. Event data is the level ID.",
            CAP_PAIMON_ECOSYSTEM, EVT_THUMB_LOADED, false,
            {}
        },
        {
            "event.music_track_changed", BlockCategory::Event, BlockShape::Hat,
            "Al cambiar cancion del menu", "When menu song changes",
            "Paimbnails: se dispara cuando la musica del menu cambia de pista. El dato del evento es el nombre de la pista.",
            "Paimbnails: fires when the menu music player changes track. Event data is the track name.",
            CAP_PAIMON_ECOSYSTEM, EVT_MUSIC_TRACK, false,
            {}
        },
        {
            "event.global_signal", BlockCategory::Event, BlockShape::Hat,
            "Al recibir senal global", "When global signal received",
            "Escucha senales enviadas por CUALQUIER Paimon Mod con 'Enviar senal global'. Sirve para que varios mods colaboren.",
            "Listens for signals sent by ANY Paimon Mod with 'Broadcast global signal'. Lets several mods cooperate.",
            CAP_MOD_BRIDGE, EVT_GLOBAL_SIGNAL, false,
            {
                {"signal", "Senal", "Signal", ValueKind::Text, "senal_global", {}}
            }
        },
        {
            "asset.fade", BlockCategory::Scene, BlockShape::Command,
            "Desvanecer Asset o Grupo", "Fade Asset or Group",
            "Cambia la opacidad de un asset o grupo de forma suave.",
            "Smoothly fades an asset or group to an opacity.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "0", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.4", {}}
            }
        },
        {
            "asset.bounce", BlockCategory::Scene, BlockShape::Command,
            "Rebote de Asset", "Bounce Asset",
            "Hace saltar un asset o grupo hacia arriba y volver, como un rebote.",
            "Makes an asset or group hop up and land back.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"height", "Altura", "Height", ValueKind::Number, "20", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.4", {}}
            }
        },
        {
            "asset.shake", BlockCategory::Scene, BlockShape::Command,
            "Sacudir Asset", "Shake Asset",
            "Sacude un asset o grupo durante unos segundos.",
            "Shakes an asset or group for a short time.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"intensity", "Fuerza (1..20)", "Strength (1..20)", ValueKind::Number, "6", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.3", {}}
            }
        },
        {
            "asset.pulse_once", BlockCategory::Scene, BlockShape::Command,
            "Latido de Asset", "Pulse Asset once",
            "Agranda un momento el asset y lo devuelve a su escala (efecto 'pop').",
            "Briefly scales the asset up and back (pop effect).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"scale", "Escala pico", "Peak scale", ValueKind::Number, "1.25", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "asset.flip", BlockCategory::Scene, BlockShape::Command,
            "Voltear Asset", "Flip Asset",
            "Voltea la imagen horizontal y/o verticalmente.",
            "Mirrors the sprite horizontally and/or vertically.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"flip_x", "Voltear X", "Flip X", ValueKind::Choice, "true", {"true", "false"}},
                {"flip_y", "Voltear Y", "Flip Y", ValueKind::Choice, "false", {"false", "true"}}
            }
        },
        {
            "asset.follow_mouse", BlockCategory::Scene, BlockShape::Command,
            "Asset sigue al cursor", "Asset follows cursor",
            "follow: va hacia el cursor. parallax: se desplaza un poco segun el cursor. look_at: gira mirando al cursor. off: desactiva.",
            "follow: moves toward the cursor. parallax: shifts slightly with the cursor. look_at: rotates to face it. off: disables.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"target", "ID o group:nombre", "ID or group:name", ValueKind::Text, "asset_1", {}},
                {"mode", "Modo", "Mode", ValueKind::Choice, "follow", {"follow", "parallax", "look_at", "off"}},
                {"strength", "Fuerza (0.01..1)", "Strength (0.01..1)", ValueKind::Number, "0.15", {}}
            }
        },
        {
            "asset.clone", BlockCategory::Scene, BlockShape::Command,
            "Clonar Asset", "Clone Asset",
            "Crea una copia de un asset existente con otro ID, desplazada dX, dY.",
            "Creates a copy of an existing asset with a new ID, offset by dX, dY.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"source", "ID original", "Source ID", ValueKind::Text, "asset_1", {}},
                {"new_id", "ID nuevo", "New ID", ValueKind::Text, "asset_2", {}},
                {"dx", "Delta X", "Delta X", ValueKind::Number, "30", {}},
                {"dy", "Delta Y", "Delta Y", ValueKind::Number, "0", {}}
            }
        },
        {
            "sensor.event_text", BlockCategory::Sensor, BlockShape::Reporter,
            "dato del evento (texto)", "event data (text)",
            "Texto que trajo el evento que inicio este guion: tecla, pantalla, modo, respuesta de una pregunta, etc.",
            "Text carried by the event that started this script: key, screen, gamemode, answer to a question, etc.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "sensor.event_number", BlockCategory::Sensor, BlockShape::Reporter,
            "dato del evento (numero)", "event data (number)",
            "Numero que trajo el evento: porcentaje al morir, ID del nivel de la miniatura, numero de intento, etc.",
            "Number carried by the event: percent at death, thumbnail level ID, attempt number, etc.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "sensor.asset_exists", BlockCategory::Sensor, BlockShape::Boolean,
            "existe el asset", "asset exists",
            "Verdadero si este mod ya creo un asset con ese ID.",
            "True if this mod has spawned an asset with this ID.",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}}
            }
        },
        {
            "sensor.asset_hovered", BlockCategory::Sensor, BlockShape::Boolean,
            "cursor sobre el asset", "cursor over asset",
            "Verdadero si el cursor esta encima del asset (ideal para efectos al pasar el raton).",
            "True while the cursor is over the asset (hover effects).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "asset_1", {}}
            }
        },
        {
            "sensor.asset_count", BlockCategory::Sensor, BlockShape::Reporter,
            "cantidad de assets del grupo", "assets in group",
            "Cuantos assets de este mod hay en el grupo (* = todos).",
            "How many assets of this mod are in the group (* = all).",
            CAP_SCENE_ASSETS, EVT_NONE, false,
            {
                {"group", "Grupo", "Group", ValueKind::Text, "*", {}}
            }
        },
        {
            "sensor.time_in_attempt", BlockCategory::Sensor, BlockShape::Reporter,
            "segundos del intento", "attempt seconds",
            "Segundos transcurridos desde que empezo el intento actual.",
            "Seconds since the current attempt started.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.jumps_attempt", BlockCategory::Sensor, BlockShape::Reporter,
            "saltos del intento", "attempt jumps",
            "Veces que pulsaste salto en el intento actual.",
            "Jump presses during the current attempt.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.player_rotation", BlockCategory::Sensor, BlockShape::Reporter,
            "rotacion del jugador", "player rotation",
            "Angulo actual del icono del jugador en grados.",
            "Current player icon angle in degrees.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.is_on_ground", BlockCategory::Sensor, BlockShape::Boolean,
            "jugador en el suelo", "player on ground",
            "Verdadero si el jugador esta tocando el suelo.",
            "True while the player touches the ground.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.level_author", BlockCategory::Sensor, BlockShape::Reporter,
            "creador del nivel", "level creator",
            "Nombre del creador del nivel actual (juego o pantalla de info).",
            "Creator name of the current level (gameplay or info screen).",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.level_likes", BlockCategory::Sensor, BlockShape::Reporter,
            "likes del nivel", "level likes",
            "Likes del nivel actual.",
            "Likes of the current level.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.level_downloads", BlockCategory::Sensor, BlockShape::Reporter,
            "descargas del nivel", "level downloads",
            "Descargas del nivel actual.",
            "Downloads of the current level.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.is_paused", BlockCategory::Sensor, BlockShape::Boolean,
            "juego en pausa", "game is paused",
            "Verdadero si el menu de pausa esta abierto.",
            "True while the pause menu is open.",
            CAP_GAMEPLAY_READ, EVT_NONE, false,
            {}
        },
        {
            "sensor.clock", BlockCategory::Sensor, BlockShape::Reporter,
            "reloj del sistema", "system clock",
            "Hora real del dispositivo: hora, minuto, segundo, dia de semana (0=domingo), dia, mes, ano o unix.",
            "Device real time: hour, minute, second, weekday (0=Sunday), day, month, year or unix.",
            CAP_NONE, EVT_NONE, false,
            {
                {"unit", "Unidad", "Unit", ValueKind::Choice, "hour", {"hour", "minute", "second", "weekday", "day", "month", "year", "unix"}}
            }
        },
        {
            "sensor.delta_time", BlockCategory::Sensor, BlockShape::Reporter,
            "segundos del ultimo frame", "last frame seconds",
            "Tiempo (s) del ultimo frame. Multiplica velocidades por esto para animar igual a cualquier FPS.",
            "Duration (s) of the last frame. Multiply speeds by it to animate the same at any FPS.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "sensor.language", BlockCategory::Sensor, BlockShape::Reporter,
            "idioma de Paimbnails", "Paimbnails language",
            "Devuelve 'es' o 'en' segun el idioma elegido en Paimbnails.",
            "Returns 'es' or 'en' depending on the Paimbnails language.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "sensor.platform", BlockCategory::Sensor, BlockShape::Reporter,
            "plataforma", "platform",
            "windows, android, mac o ios.",
            "windows, android, mac or ios.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "sensor.is_safe_mode", BlockCategory::Sensor, BlockShape::Boolean,
            "Safe Mode activo", "Safe Mode active",
            "Verdadero si algun mod sandbox tiene el Safe Mode activado.",
            "True if any sandbox mod forces Safe Mode.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "ui.ask", BlockCategory::UI, BlockShape::Command,
            "Preguntar Si / No", "Ask Yes / No",
            "Abre una ventana con dos botones. Al responder envia la senal indicada; el dato del evento sera 'yes' o 'no'.",
            "Opens a two-button popup. When answered it broadcasts the given signal; event data will be 'yes' or 'no'.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"title", "Titulo", "Title", ValueKind::Text, "Pregunta", {}},
                {"message", "Mensaje", "Message", ValueKind::Text, "Quieres activar el efecto?", {}},
                {"yes", "Boton Si", "Yes button", ValueKind::Text, "Si", {}},
                {"no", "Boton No", "No button", ValueKind::Text, "No", {}},
                {"signal", "Senal de respuesta", "Answer signal", ValueKind::Text, "respuesta", {}}
            }
        },
        {
            "ui.caption", BlockCategory::UI, BlockShape::Command,
            "Subtitulo inferior", "Bottom caption",
            "Muestra un subtitulo en la parte inferior que aparece y se desvanece.",
            "Shows a caption at the bottom that fades in and out.",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Hola!", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFFFFF", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "2.5", {}}
            }
        },
        {
            "ui.countdown", BlockCategory::UI, BlockShape::Command,
            "Cuenta regresiva HUD", "HUD countdown",
            "Muestra un contador que baja hasta 0. Al terminar envia la senal indicada (opcional).",
            "Shows a timer counting down to 0. When done it broadcasts the given signal (optional).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"id", "ID", "ID", ValueKind::Text, "timer", {}},
                {"seconds", "Segundos", "Seconds", ValueKind::Number, "10", {}},
                {"anchor", "Posicion", "Position", ValueKind::Choice, "top-center", {"top-left", "top-center", "top-right", "bottom-left", "bottom-center", "bottom-right"}},
                {"color", "Color", "Color", ValueKind::Color, "#FFD84D", {}},
                {"signal", "Senal al terminar", "Signal when done", ValueKind::Text, "", {}}
            }
        },
        {
            "ui.typewriter", BlockCategory::UI, BlockShape::Command,
            "Texto maquina de escribir", "Typewriter text",
            "Escribe un texto letra por letra en la posicion (X, Y) de la pantalla.",
            "Types a text letter by letter at screen position (X, Y).",
            CAP_UI_OVERLAY, EVT_NONE, false,
            {
                {"id", "ID", "ID", ValueKind::Text, "tw_1", {}},
                {"text", "Texto", "Text", ValueKind::Text, "Bienvenido a mi mod...", {}},
                {"x", "Pos X", "Pos X", ValueKind::Number, "284", {}},
                {"y", "Pos Y", "Pos Y", ValueKind::Number, "60", {}},
                {"speed", "Letras por segundo", "Letters per second", ValueKind::Number, "30", {}},
                {"color", "Color", "Color", ValueKind::Color, "#FFFFFF", {}}
            }
        },
        {
            "visual.letterbox", BlockCategory::Visual, BlockShape::Command,
            "Barras de cine", "Cinema bars",
            "Muestra barras negras arriba y abajo (tamano 0..0.25 de la pantalla). Tamano 0 las quita.",
            "Shows black bars at top and bottom (size 0..0.25 of the screen). Size 0 removes them.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"size", "Tamano (0..0.25)", "Size (0..0.25)", ValueKind::Number, "0.12", {}},
                {"duration", "Transicion (s)", "Transition (s)", ValueKind::Number, "0.4", {}}
            }
        },
        {
            "visual.mouse_trail", BlockCategory::Visual, BlockShape::Command,
            "Estela del cursor", "Cursor trail",
            "Deja particulas detras del cursor mientras este activo.",
            "Leaves particles behind the cursor while enabled.",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"enabled", "Activo", "Enabled", ValueKind::Choice, "true", {"true", "false"}},
                {"preset", "Tipo", "Preset", ValueKind::Choice, "sparks", {"sparks", "stars", "hearts", "rainbow"}},
                {"rate", "Particulas/s (5..60)", "Particles/s (5..60)", ValueKind::Number, "30", {}}
            }
        },
        {
            "visual.screen_fade", BlockCategory::Visual, BlockShape::Command,
            "Fundido de pantalla", "Screen fade",
            "Funde la pantalla a un color, lo mantiene y vuelve (como una transicion).",
            "Fades the screen to a color, holds, then fades back (like a transition).",
            CAP_VISUAL_FX, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#000000", {}},
                {"fade_in", "Entrada (s)", "Fade in (s)", ValueKind::Number, "0.3", {}},
                {"hold", "Mantener (s)", "Hold (s)", ValueKind::Number, "0.2", {}},
                {"fade_out", "Salida (s)", "Fade out (s)", ValueKind::Number, "0.3", {}}
            }
        },
        {
            "audio.play_sfx_file", BlockCategory::Audio, BlockShape::Command,
            "Reproducir sonido (archivo)", "Play sound (file)",
            "Reproduce cualquier sonido del juego o de Geode por nombre de archivo (ej. s4451.ogg).",
            "Plays any game or Geode sound by file name (e.g. s4451.ogg).",
            CAP_AUDIO_PLAY, EVT_NONE, false,
            {
                {"file", "Archivo", "File", ValueKind::Text, "explode_11.ogg", {}},
                {"volume", "Volumen (0..1)", "Volume (0..1)", ValueKind::Number, "0.8", {}},
                {"pitch", "Pitch (0.5..2)", "Pitch (0.5..2)", ValueKind::Number, "1.0", {}}
            }
        },
        {
            "audio.fade_music", BlockCategory::Audio, BlockShape::Command,
            "Fundir volumen de musica", "Fade music volume",
            "Lleva el volumen de la musica a un valor de forma gradual (se restaura al quitar el mod).",
            "Gradually moves music volume to a value (restored when the mod is removed).",
            CAP_AUDIO_MIX, EVT_NONE, false,
            {
                {"volume", "Volumen (0..1)", "Volume (0..1)", ValueKind::Number, "0.3", {}},
                {"duration", "Duracion (s)", "Duration (s)", ValueKind::Number, "1.5", {}}
            }
        },
        {
            "control.forever", BlockCategory::Control, BlockShape::CBlock,
            "Por siempre", "Forever",
            "Repite su contenido sin fin, esperando 1 frame en cada vuelta para no congelar el juego.",
            "Repeats its content forever, waiting 1 frame on each loop so the game never freezes.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "control.repeat_until", BlockCategory::Control, BlockShape::CBlock,
            "Repetir hasta que", "Repeat until",
            "Repite el contenido hasta que la condicion sea verdadera (maximo de vueltas por seguridad).",
            "Repeats the content until the condition is true (capped for safety).",
            CAP_NONE, EVT_NONE, false,
            {
                {"condition", "Condicion", "Condition", ValueKind::Bool, "false", {}},
                {"max_iter", "Max vueltas (1..1000)", "Max loops (1..1000)", ValueKind::Number, "100", {}}
            }
        },
        {
            "control.for_range", BlockCategory::Control, BlockShape::CBlock,
            "Contar con variable", "Count with variable",
            "Repite el contenido guardando en la variable cada numero desde 'desde' hasta 'hasta' (max 1000 vueltas).",
            "Repeats the content storing each number from 'from' to 'to' in the variable (max 1000 loops).",
            CAP_NONE, EVT_NONE, false,
            {
                {"var", "Variable", "Variable", ValueKind::Text, "i", {}},
                {"from", "Desde", "From", ValueKind::Number, "1", {}},
                {"to", "Hasta", "To", ValueKind::Number, "10", {}},
                {"step", "Paso", "Step", ValueKind::Number, "1", {}}
            }
        },
        {
            "control.wait_until", BlockCategory::Control, BlockShape::Command,
            "Esperar hasta que", "Wait until",
            "Pausa el guion hasta que la condicion sea verdadera o pase el tiempo limite.",
            "Pauses the script until the condition is true or the timeout passes.",
            CAP_NONE, EVT_NONE, false,
            {
                {"condition", "Condicion", "Condition", ValueKind::Bool, "true", {}},
                {"timeout", "Limite (s)", "Timeout (s)", ValueKind::Number, "10", {}}
            }
        },
        {
            "control.wait_frame", BlockCategory::Control, BlockShape::Command,
            "Esperar 1 frame", "Wait 1 frame",
            "Pausa el guion hasta el siguiente frame.",
            "Pauses the script until the next frame.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "control.stop", BlockCategory::Control, BlockShape::Command,
            "Detener este guion", "Stop this script",
            "Termina el guion actual inmediatamente.",
            "Ends the current script immediately.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "control.broadcast_global", BlockCategory::Control, BlockShape::Command,
            "Enviar senal global", "Broadcast global signal",
            "Envia una senal a TODOS los Paimon Mods activos (bloque 'Al recibir senal global').",
            "Sends a signal to ALL active Paimon Mods ('When global signal received' block).",
            CAP_MOD_BRIDGE, EVT_NONE, false,
            {
                {"signal", "Senal", "Signal", ValueKind::Text, "senal_global", {}},
                {"value", "Dato", "Data", ValueKind::Any, "", {}}
            }
        },
        {
            "logic.xor", BlockCategory::Logic, BlockShape::Boolean,
            "A o B (exclusivo)", "A xor B",
            "Verdadero si solo una de las dos es verdadera.",
            "True if exactly one of them is true.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Bool, "true", {}},
                {"b", "B", "B", ValueKind::Bool, "false", {}}
            }
        },
        {
            "logic.between", BlockCategory::Logic, BlockShape::Boolean,
            "entre min y max", "between min and max",
            "Verdadero si el valor esta entre minimo y maximo (incluidos).",
            "True if the value is between min and max (inclusive).",
            CAP_NONE, EVT_NONE, false,
            {
                {"x", "Valor", "Value", ValueKind::Number, "50", {}},
                {"min", "Min", "Min", ValueKind::Number, "0", {}},
                {"max", "Max", "Max", ValueKind::Number, "100", {}}
            }
        },
        {
            "logic.ternary", BlockCategory::Logic, BlockShape::Reporter,
            "si cond. entonces A si no B", "if cond then A else B",
            "Devuelve A si la condicion es verdadera, o B si no.",
            "Returns A when the condition is true, otherwise B.",
            CAP_NONE, EVT_NONE, false,
            {
                {"condition", "Condicion", "Condition", ValueKind::Bool, "true", {}},
                {"a", "Entonces", "Then", ValueKind::Any, "si", {}},
                {"b", "Si no", "Else", ValueKind::Any, "no", {}}
            }
        },
        {
            "logic.chance", BlockCategory::Logic, BlockShape::Boolean,
            "probabilidad %", "chance %",
            "Verdadero aleatoriamente segun el porcentaje (50 = mitad de las veces).",
            "Randomly true with the given percent (50 = half the time).",
            CAP_NONE, EVT_NONE, false,
            {
                {"percent", "Porcentaje", "Percent", ValueKind::Number, "50", {}}
            }
        },
        {
            "logic.is_empty", BlockCategory::Logic, BlockShape::Boolean,
            "esta vacio", "is empty",
            "Verdadero si el texto esta vacio.",
            "True if the text is empty.",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Valor", "Value", ValueKind::Any, "", {}}
            }
        },
        {
            "logic.bool", BlockCategory::Logic, BlockShape::Boolean,
            "verdadero / falso", "true / false",
            "Un valor fijo verdadero o falso para conectar en varias entradas.",
            "A fixed true/false value to wire into several inputs.",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Valor", "Value", ValueKind::Choice, "true", {"true", "false"}}
            }
        },
        {
            "math.number", BlockCategory::Math, BlockShape::Reporter,
            "numero", "number",
            "Un numero fijo. Conectalo a varias entradas para cambiarlas todas a la vez.",
            "A fixed number. Wire it into several inputs to change them all at once.",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Valor", "Value", ValueKind::Number, "10", {}}
            }
        },
        {
            "math.random_int", BlockCategory::Math, BlockShape::Reporter,
            "entero aleatorio", "random integer",
            "Numero entero aleatorio entre min y max (incluidos).",
            "Random whole number between min and max (inclusive).",
            CAP_NONE, EVT_NONE, false,
            {
                {"min", "Min", "Min", ValueKind::Number, "1", {}},
                {"max", "Max", "Max", ValueKind::Number, "6", {}}
            }
        },
        {
            "math.atan2", BlockCategory::Math, BlockShape::Reporter,
            "angulo de (x, y)", "angle of (x, y)",
            "Angulo en grados del vector (x, y). Util para girar hacia algo.",
            "Angle in degrees of the (x, y) vector. Useful to rotate toward something.",
            CAP_NONE, EVT_NONE, false,
            {
                {"y", "Y", "Y", ValueKind::Number, "1", {}},
                {"x", "X", "X", ValueKind::Number, "1", {}}
            }
        },
        {
            "math.round_to", BlockCategory::Math, BlockShape::Reporter,
            "redondear a decimales", "round to decimals",
            "Redondea el numero a N decimales.",
            "Rounds the number to N decimals.",
            CAP_NONE, EVT_NONE, false,
            {
                {"x", "Valor", "Value", ValueKind::Number, "3.14159", {}},
                {"decimals", "Decimales (0..6)", "Decimals (0..6)", ValueKind::Number, "2", {}}
            }
        },
        {
            "math.func", BlockCategory::Math, BlockShape::Reporter,
            "funcion avanzada", "advanced function",
            "ceil, sign, exp, ln, log10, tan, int, frac o neg de un numero.",
            "ceil, sign, exp, ln, log10, tan, int, frac or neg of a number.",
            CAP_NONE, EVT_NONE, false,
            {
                {"fn", "Funcion", "Function", ValueKind::Choice, "ceil", {"ceil", "sign", "exp", "ln", "log10", "tan", "int", "frac", "neg"}},
                {"x", "Valor", "Value", ValueKind::Number, "1.5", {}}
            }
        },
        {
            "math.wave", BlockCategory::Math, BlockShape::Reporter,
            "onda animada", "animated wave",
            "Valor que oscila con el tiempo (sin, triangle, square, saw). Perfecto para animar escala, color o posicion.",
            "A value that oscillates over time (sin, triangle, square, saw). Great for animating scale, color or position.",
            CAP_NONE, EVT_NONE, false,
            {
                {"shape", "Forma", "Shape", ValueKind::Choice, "sin", {"sin", "triangle", "square", "saw"}},
                {"period", "Periodo (s)", "Period (s)", ValueKind::Number, "2", {}},
                {"amplitude", "Amplitud", "Amplitude", ValueKind::Number, "1", {}},
                {"offset", "Desplazamiento", "Offset", ValueKind::Number, "0", {}}
            }
        },
        {
            "math.smoothstep", BlockCategory::Math, BlockShape::Reporter,
            "suavizado (smoothstep)", "smoothstep",
            "Transicion suave de 0 a 1 cuando x va de borde0 a borde1.",
            "Smooth 0..1 transition as x goes from edge0 to edge1.",
            CAP_NONE, EVT_NONE, false,
            {
                {"edge0", "Borde 0", "Edge 0", ValueKind::Number, "0", {}},
                {"edge1", "Borde 1", "Edge 1", ValueKind::Number, "1", {}},
                {"x", "X", "X", ValueKind::Number, "0.5", {}}
            }
        },
        {
            "math.ping_pong", BlockCategory::Math, BlockShape::Reporter,
            "ida y vuelta", "ping pong",
            "Hace que t vaya de 0 a longitud y vuelva, una y otra vez.",
            "Makes t go from 0 to length and back, repeatedly.",
            CAP_NONE, EVT_NONE, false,
            {
                {"t", "T", "T", ValueKind::Number, "0", {}},
                {"length", "Longitud", "Length", ValueKind::Number, "1", {}}
            }
        },
        {
            "math.angle_to", BlockCategory::Math, BlockShape::Reporter,
            "angulo hacia punto", "angle to point",
            "Angulo en grados desde (x1, y1) hacia (x2, y2).",
            "Angle in degrees from (x1, y1) to (x2, y2).",
            CAP_NONE, EVT_NONE, false,
            {
                {"x1", "X1", "X1", ValueKind::Number, "0", {}},
                {"y1", "Y1", "Y1", ValueKind::Number, "0", {}},
                {"x2", "X2", "X2", ValueKind::Number, "100", {}},
                {"y2", "Y2", "Y2", ValueKind::Number, "100", {}}
            }
        },
        {
            "math.percent", BlockCategory::Math, BlockShape::Reporter,
            "porcentaje de", "percent of",
            "Calcula (valor / total) x 100.",
            "Computes (value / total) x 100.",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Valor", "Value", ValueKind::Number, "25", {}},
                {"total", "Total", "Total", ValueKind::Number, "200", {}}
            }
        },
        {
            "math.snap", BlockCategory::Math, BlockShape::Reporter,
            "ajustar a cuadricula", "snap to grid",
            "Redondea el valor al multiplo de paso mas cercano.",
            "Rounds the value to the nearest multiple of step.",
            CAP_NONE, EVT_NONE, false,
            {
                {"x", "Valor", "Value", ValueKind::Number, "47", {}},
                {"step", "Paso", "Step", ValueKind::Number, "10", {}}
            }
        },
        {
            "math.pi", BlockCategory::Math, BlockShape::Reporter,
            "pi", "pi",
            "El numero pi (3.14159...).",
            "The number pi (3.14159...).",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "text.substring", BlockCategory::Text, BlockShape::Reporter,
            "parte del texto", "substring",
            "Devuelve 'largo' letras empezando en 'inicio' (0 = primera).",
            "Returns 'length' letters starting at 'start' (0 = first).",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Paimbnails", {}},
                {"start", "Inicio", "Start", ValueKind::Number, "0", {}},
                {"length", "Largo", "Length", ValueKind::Number, "5", {}}
            }
        },
        {
            "text.starts_with", BlockCategory::Text, BlockShape::Boolean,
            "texto empieza con", "text starts with",
            "Verdadero si el texto empieza con el prefijo.",
            "True if the text starts with the prefix.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Paimbnails", {}},
                {"prefix", "Prefijo", "Prefix", ValueKind::Text, "Paim", {}}
            }
        },
        {
            "text.ends_with", BlockCategory::Text, BlockShape::Boolean,
            "texto termina con", "text ends with",
            "Verdadero si el texto termina con el sufijo.",
            "True if the text ends with the suffix.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Paimbnails", {}},
                {"suffix", "Sufijo", "Suffix", ValueKind::Text, "nails", {}}
            }
        },
        {
            "text.trim", BlockCategory::Text, BlockShape::Reporter,
            "quitar espacios", "trim spaces",
            "Quita los espacios al inicio y al final.",
            "Removes spaces at the start and end.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "  hola  ", {}}
            }
        },
        {
            "text.repeat", BlockCategory::Text, BlockShape::Reporter,
            "repetir texto", "repeat text",
            "Repite el texto N veces (max 512 letras).",
            "Repeats the text N times (max 512 characters).",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "ja", {}},
                {"count", "Veces", "Times", ValueKind::Number, "3", {}}
            }
        },
        {
            "text.reverse", BlockCategory::Text, BlockShape::Reporter,
            "invertir texto", "reverse text",
            "Escribe el texto al reves.",
            "Writes the text backwards.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "hola", {}}
            }
        },
        {
            "text.index_of", BlockCategory::Text, BlockShape::Reporter,
            "posicion en texto", "index in text",
            "Posicion donde aparece la busqueda (-1 si no esta).",
            "Position of the search text (-1 if missing).",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Hola GD", {}},
                {"needle", "Buscar", "Find", ValueKind::Text, "GD", {}}
            }
        },
        {
            "text.to_number", BlockCategory::Text, BlockShape::Reporter,
            "texto a numero", "text to number",
            "Convierte un texto como '42.5' en numero (0 si no es valido).",
            "Converts text like '42.5' into a number (0 if invalid).",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "42", {}}
            }
        },
        {
            "text.format_number", BlockCategory::Text, BlockShape::Reporter,
            "numero con decimales", "number with decimals",
            "Escribe el numero con N decimales fijos (ej. 3.50).",
            "Writes the number with N fixed decimals (e.g. 3.50).",
            CAP_NONE, EVT_NONE, false,
            {
                {"value", "Numero", "Number", ValueKind::Number, "3.5", {}},
                {"decimals", "Decimales (0..6)", "Decimals (0..6)", ValueKind::Number, "2", {}}
            }
        },
        {
            "text.char_at", BlockCategory::Text, BlockShape::Reporter,
            "letra en posicion", "letter at",
            "Letra en la posicion indicada (0 = primera).",
            "Letter at the given position (0 = first).",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "Paimon", {}},
                {"index", "Posicion", "Index", ValueKind::Number, "0", {}}
            }
        },
        {
            "text.count", BlockCategory::Text, BlockShape::Reporter,
            "contar apariciones", "count occurrences",
            "Cuantas veces aparece la busqueda en el texto.",
            "How many times the search text appears.",
            CAP_NONE, EVT_NONE, false,
            {
                {"text", "Texto", "Text", ValueKind::Text, "banana", {}},
                {"needle", "Buscar", "Find", ValueKind::Text, "a", {}}
            }
        },
        {
            "text.join3", BlockCategory::Text, BlockShape::Reporter,
            "unir 3 textos", "join 3 texts",
            "Une tres textos o numeros en uno.",
            "Joins three texts or numbers into one.",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "A", "A", ValueKind::Text, "Hola ", {}},
                {"b", "B", "B", ValueKind::Text, "mundo", {}},
                {"c", "C", "C", ValueKind::Text, "!", {}}
            }
        },
        {
            "text.newline", BlockCategory::Text, BlockShape::Reporter,
            "salto de linea", "line break",
            "Un salto de linea para textos de varias lineas.",
            "A line break for multi-line texts.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "color.rgb", BlockCategory::Color, BlockShape::Reporter,
            "color RGB", "RGB color",
            "Crea un color desde rojo, verde y azul (0..255).",
            "Builds a color from red, green and blue (0..255).",
            CAP_NONE, EVT_NONE, false,
            {
                {"r", "Rojo", "Red", ValueKind::Number, "255", {}},
                {"g", "Verde", "Green", ValueKind::Number, "105", {}},
                {"b", "Azul", "Blue", ValueKind::Number, "180", {}}
            }
        },
        {
            "color.hsv", BlockCategory::Color, BlockShape::Reporter,
            "color HSV", "HSV color",
            "Crea un color desde tono (0..360), saturacion y brillo (0..1).",
            "Builds a color from hue (0..360), saturation and value (0..1).",
            CAP_NONE, EVT_NONE, false,
            {
                {"h", "Tono", "Hue", ValueKind::Number, "200", {}},
                {"s", "Saturacion", "Saturation", ValueKind::Number, "0.8", {}},
                {"v", "Brillo", "Value", ValueKind::Number, "1", {}}
            }
        },
        {
            "color.mix", BlockCategory::Color, BlockShape::Reporter,
            "mezclar colores", "mix colors",
            "Mezcla dos colores (t = 0 da A, t = 1 da B).",
            "Blends two colors (t = 0 gives A, t = 1 gives B).",
            CAP_NONE, EVT_NONE, false,
            {
                {"a", "Color A", "Color A", ValueKind::Color, "#FF66CC", {}},
                {"b", "Color B", "Color B", ValueKind::Color, "#55F2FF", {}},
                {"t", "T (0..1)", "T (0..1)", ValueKind::Number, "0.5", {}}
            }
        },
        {
            "color.random", BlockCategory::Color, BlockShape::Reporter,
            "color aleatorio", "random color",
            "Un color vivo aleatorio.",
            "A random vivid color.",
            CAP_NONE, EVT_NONE, false,
            {}
        },
        {
            "color.rainbow", BlockCategory::Color, BlockShape::Reporter,
            "color arcoiris", "rainbow color",
            "Color que recorre el arcoiris con el tiempo.",
            "A color that cycles through the rainbow over time.",
            CAP_NONE, EVT_NONE, false,
            {
                {"speed", "Velocidad", "Speed", ValueKind::Number, "1", {}},
                {"offset", "Desfase (0..1)", "Offset (0..1)", ValueKind::Number, "0", {}}
            }
        },
        {
            "color.brightness", BlockCategory::Color, BlockShape::Reporter,
            "aclarar / oscurecer", "lighten / darken",
            "Multiplica el brillo del color (>1 aclara, <1 oscurece).",
            "Multiplies the color brightness (>1 lighter, <1 darker).",
            CAP_NONE, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#55F2FF", {}},
                {"factor", "Factor", "Factor", ValueKind::Number, "0.6", {}}
            }
        },
        {
            "color.channel", BlockCategory::Color, BlockShape::Reporter,
            "canal del color", "color channel",
            "Devuelve el valor rojo, verde o azul (0..255) de un color.",
            "Returns the red, green or blue value (0..255) of a color.",
            CAP_NONE, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#FF8800", {}},
                {"channel", "Canal", "Channel", ValueKind::Choice, "r", {"r", "g", "b"}}
            }
        },
        {
            "color.invert", BlockCategory::Color, BlockShape::Reporter,
            "color invertido", "inverted color",
            "Devuelve el color opuesto.",
            "Returns the opposite color.",
            CAP_NONE, EVT_NONE, false,
            {
                {"color", "Color", "Color", ValueKind::Color, "#FF8800", {}}
            }
        },
        {
            "data.list_set", BlockCategory::Data, BlockShape::Command,
            "Cambiar elemento de lista", "Set list item",
            "Reemplaza el elemento en el indice indicado.",
            "Replaces the item at the given index.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"index", "Indice", "Index", ValueKind::Number, "0", {}},
                {"value", "Valor", "Value", ValueKind::Any, "nuevo", {}}
            }
        },
        {
            "data.list_insert", BlockCategory::Data, BlockShape::Command,
            "Insertar en lista", "Insert into list",
            "Inserta un elemento en el indice indicado.",
            "Inserts an item at the given index.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"index", "Indice", "Index", ValueKind::Number, "0", {}},
                {"value", "Valor", "Value", ValueKind::Any, "item", {}}
            }
        },
        {
            "data.list_index_of", BlockCategory::Data, BlockShape::Reporter,
            "indice en lista", "index in list",
            "Indice del valor en la lista (-1 si no esta).",
            "Index of the value in the list (-1 if missing).",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"value", "Valor", "Value", ValueKind::Any, "item", {}}
            }
        },
        {
            "data.list_join", BlockCategory::Data, BlockShape::Reporter,
            "unir lista en texto", "join list into text",
            "Une todos los elementos con un separador.",
            "Joins all items with a separator.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"sep", "Separador", "Separator", ValueKind::Text, ", ", {}}
            }
        },
        {
            "data.list_sum", BlockCategory::Data, BlockShape::Reporter,
            "suma de la lista", "list sum",
            "Suma todos los numeros de la lista.",
            "Adds all numbers in the list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}}
            }
        },
        {
            "data.list_random", BlockCategory::Data, BlockShape::Reporter,
            "elemento aleatorio", "random item",
            "Devuelve un elemento al azar de la lista.",
            "Returns a random item from the list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}}
            }
        },
        {
            "data.list_shuffle", BlockCategory::Data, BlockShape::Command,
            "Mezclar lista", "Shuffle list",
            "Desordena la lista al azar.",
            "Randomly reorders the list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}}
            }
        },
        {
            "data.list_sort", BlockCategory::Data, BlockShape::Command,
            "Ordenar lista", "Sort list",
            "Ordena la lista de menor a mayor (asc) o al reves (desc).",
            "Sorts the list ascending (asc) or descending (desc).",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"order", "Orden", "Order", ValueKind::Choice, "asc", {"asc", "desc"}}
            }
        },
        {
            "data.list_from_text", BlockCategory::Data, BlockShape::Command,
            "Lista desde texto", "List from text",
            "Divide un texto por un separador y guarda las partes en la lista.",
            "Splits a text by a separator into the list.",
            CAP_NONE, EVT_NONE, false,
            {
                {"list", "Lista", "List", ValueKind::Text, "items", {}},
                {"text", "Texto", "Text", ValueKind::Text, "rojo,verde,azul", {}},
                {"sep", "Separador", "Separator", ValueKind::Text, ",", {}}
            }
        },
        {
            "data.var_exists", BlockCategory::Data, BlockShape::Boolean,
            "existe variable", "variable exists",
            "Verdadero si la variable ya tiene un valor.",
            "True if the variable has been set.",
            CAP_NONE, EVT_NONE, false,
            {
                {"name", "Nombre", "Name", ValueKind::Text, "contador", {}}
            }
        },
        {
            "data.delete_var", BlockCategory::Data, BlockShape::Command,
            "Borrar variable", "Delete variable",
            "Elimina una variable local.",
            "Deletes a local variable.",
            CAP_NONE, EVT_NONE, false,
            {
                {"name", "Nombre", "Name", ValueKind::Text, "contador", {}}
            }
        },
        {
            "data.persist_has", BlockCategory::Data, BlockShape::Boolean,
            "existe dato guardado", "saved data exists",
            "Verdadero si hay un dato persistente con esa clave.",
            "True if persistent data exists for the key.",
            CAP_STORAGE_LOCAL, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "total_deaths", {}}
            }
        },
        {
            "data.persist_delete", BlockCategory::Data, BlockShape::Command,
            "Borrar dato guardado", "Delete saved data",
            "Elimina un dato persistente de este mod.",
            "Deletes a persistent value of this mod.",
            CAP_STORAGE_LOCAL, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "total_deaths", {}}
            }
        },
        {
            "data.global_set", BlockCategory::Data, BlockShape::Command,
            "Guardar variable global", "Set global variable",
            "Guarda un valor visible para TODOS los Paimon Mods (dura la sesion).",
            "Stores a value visible to ALL Paimon Mods (lasts the session).",
            CAP_MOD_BRIDGE, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "tema", {}},
                {"value", "Valor", "Value", ValueKind::Any, "rosa", {}}
            }
        },
        {
            "data.global_get", BlockCategory::Data, BlockShape::Reporter,
            "leer variable global", "get global variable",
            "Lee una variable global compartida entre mods.",
            "Reads a global variable shared between mods.",
            CAP_MOD_BRIDGE, EVT_NONE, false,
            {
                {"key", "Clave", "Key", ValueKind::Text, "tema", {}},
                {"fallback", "Por defecto", "Default", ValueKind::Any, "", {}}
            }
        },
        {
            "paimon.blur_screen", BlockCategory::Paimbnails, BlockShape::Command,
            "Desenfocar pantalla (Paiblur)", "Blur screen (Paiblur)",
            "Usa el blur en tiempo real de Paimbnails sobre todo lo que hay detras de tus HUDs. Intensidad 0 lo quita.",
            "Uses Paimbnails' realtime blur over everything behind your HUDs. Intensity 0 removes it.",
            CAP_VISUAL_FX | CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"intensity", "Intensidad (0..10)", "Intensity (0..10)", ValueKind::Number, "4", {}},
                {"darkness", "Oscuridad (0..0.9)", "Darkness (0..0.9)", ValueKind::Number, "0.25", {}},
                {"fade", "Fundido (s)", "Fade (s)", ValueKind::Number, "0.3", {}}
            }
        },
        {
            "paimon.blur_clear", BlockCategory::Paimbnails, BlockShape::Command,
            "Quitar desenfoque", "Remove blur",
            "Quita el desenfoque de pantalla de este mod.",
            "Removes this mod's screen blur.",
            CAP_VISUAL_FX | CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"fade", "Fundido (s)", "Fade (s)", ValueKind::Number, "0.25", {}}
            }
        },
        {
            "paimon.show_thumbnail", BlockCategory::Paimbnails, BlockShape::Command,
            "Mostrar miniatura de nivel", "Show level thumbnail",
            "Coloca la miniatura Paimbnails de un nivel como asset (0 = nivel actual). Puede llevar blur.",
            "Places a level's Paimbnails thumbnail as an asset (0 = current level). Can be blurred.",
            CAP_SCENE_ASSETS | CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"id", "ID Asset", "Asset ID", ValueKind::Text, "miniatura", {}},
                {"level_id", "ID Nivel (0=actual)", "Level ID (0=current)", ValueKind::Number, "0", {}},
                {"layer", "Layer destino", "Target layer", ValueKind::Choice, "LevelInfoLayer", {"MenuLayer", "CreatorLayer", "GJGarageLayer", "LevelSearchLayer", "LevelSelectLayer", "LevelInfoLayer", "PlayLayer", "PauseLayer", "LevelEditorLayer", "Any"}},
                {"x", "Pos X", "Pos X", ValueKind::Number, "284", {}},
                {"y", "Pos Y", "Pos Y", ValueKind::Number, "160", {}},
                {"width", "Ancho", "Width", ValueKind::Number, "160", {}},
                {"blur", "Blur (0..10)", "Blur (0..10)", ValueKind::Number, "0", {}},
                {"opacity", "Opacidad (0..1)", "Opacity (0..1)", ValueKind::Number, "1", {}},
                {"z_order", "Capa Z", "Z-Order", ValueKind::Number, "40", {}}
            }
        },
        {
            "paimon.has_thumbnail", BlockCategory::Paimbnails, BlockShape::Boolean,
            "nivel tiene miniatura", "level has thumbnail",
            "Verdadero si Paimbnails tiene una miniatura para ese nivel (0 = actual) en cache o local.",
            "True if Paimbnails has a thumbnail for that level (0 = current) cached or local.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"level_id", "ID Nivel (0=actual)", "Level ID (0=current)", ValueKind::Number, "0", {}}
            }
        },
        {
            "paimon.thumb_color", BlockCategory::Paimbnails, BlockShape::Reporter,
            "color de la miniatura", "thumbnail color",
            "Color dominante (a = principal, b = secundario) de la miniatura del nivel. Ideal para temas automaticos.",
            "Dominant color (a = main, b = secondary) of the level thumbnail. Great for automatic themes.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"level_id", "ID Nivel (0=actual)", "Level ID (0=current)", ValueKind::Number, "0", {}},
                {"which", "Cual", "Which", ValueKind::Choice, "a", {"a", "b"}}
            }
        },
        {
            "paimon.pet_hide_speech", BlockCategory::Paimbnails, BlockShape::Command,
            "Ocultar dialogo de mascota", "Hide pet speech",
            "Cierra el globo de dialogo de la mascota.",
            "Closes the pet speech bubble.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {}
        },
        {
            "paimon.pet_reaction", BlockCategory::Paimbnails, BlockShape::Command,
            "Reaccion completa de mascota", "Full pet reaction",
            "Usa las reacciones de Paimbnails (completar nivel, morir, salir de practica) con su dialogo y sonido.",
            "Uses Paimbnails reactions (level complete, death, practice exit) with their dialogue and sound.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"event", "Reaccion", "Reaction", ValueKind::Choice, "level_complete", {"level_complete", "death", "practice_exit"}}
            }
        },
        {
            "paimon.pet_affection", BlockCategory::Paimbnails, BlockShape::Reporter,
            "nivel de carino de mascota", "pet affection level",
            "Nivel de carino actual de tu mascota.",
            "Your pet's current affection level.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {}
        },
        {
            "paimon.pet_enabled", BlockCategory::Paimbnails, BlockShape::Boolean,
            "mascota activa", "pet enabled",
            "Verdadero si la mascota de Paimbnails esta activada.",
            "True if the Paimbnails pet is enabled.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {}
        },
        {
            "paimon.music_control", BlockCategory::Paimbnails, BlockShape::Command,
            "Control de musica del menu", "Menu music control",
            "Siguiente, anterior, pausa o continuar en el reproductor de musica de Paimbnails (fuera del nivel).",
            "Next, previous, pause or resume on the Paimbnails music player (outside levels).",
            CAP_AUDIO_PLAY | CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {
                {"action", "Accion", "Action", ValueKind::Choice, "next", {"next", "previous", "pause", "resume"}}
            }
        },
        {
            "paimon.music_track", BlockCategory::Paimbnails, BlockShape::Reporter,
            "cancion del menu", "menu song",
            "Nombre de la cancion que suena en el reproductor de Paimbnails.",
            "Name of the song playing in the Paimbnails player.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {}
        },
        {
            "paimon.music_paused", BlockCategory::Paimbnails, BlockShape::Boolean,
            "musica del menu en pausa", "menu music paused",
            "Verdadero si el reproductor de Paimbnails esta en pausa.",
            "True if the Paimbnails player is paused.",
            CAP_PAIMON_ECOSYSTEM, EVT_NONE, false,
            {}
        },
    };
    return catalog;
}

BlockDef const* findBlockDef(std::string_view kind) {
    static std::unordered_map<std::string_view, BlockDef const*> const index = [] {
        std::unordered_map<std::string_view, BlockDef const*> m;
        for (auto const& def : getBlockCatalog()) m.emplace(def.kind, &def);
        return m;
    }();
    auto it = index.find(kind);
    return it == index.end() ? nullptr : it->second;
}

std::vector<BlockDef const*> getBlocksByCategory(BlockCategory cat) {
    std::vector<BlockDef const*> out;
    for (auto const& def : getBlockCatalog()) {
        if (def.category == cat) out.push_back(&def);
    }
    return out;
}

std::vector<BlockCategory> const& paletteCategories() {
    static std::vector<BlockCategory> const cats = {
        BlockCategory::Event, BlockCategory::Control, BlockCategory::Scene, BlockCategory::UI,
        BlockCategory::Visual, BlockCategory::Audio, BlockCategory::Sensor, BlockCategory::Logic,
        BlockCategory::Math, BlockCategory::Text, BlockCategory::Color, BlockCategory::Data,
        BlockCategory::Paimbnails, BlockCategory::Gameplay,
    };
    return cats;
}

std::string_view hatTextFilterParam(std::string_view hatKind) {
    if (hatKind == "event.button_clicked") return "button_id";
    if (hatKind == "event.key_pressed") return "key";
    if (hatKind == "event.custom_signal" || hatKind == "event.global_signal") return "signal";
    if (hatKind == "event.mode_changed") return "mode";
    if (hatKind == "event.scene_changed") return "screen";
    if (hatKind == "event.setting_changed") return "key";
    return {};
}

std::string_view hatNumberFilterParam(std::string_view hatKind) {
    if (hatKind == "event.percent_reached") return "percent";
    if (hatKind == "event.interval" || hatKind == "event.timeout") return "seconds";
    return {};
}

std::string_view categoryName(BlockCategory cat, bool spanish) {
    switch (cat) {
        case BlockCategory::Event:      return spanish ? "Eventos" : "Events";
        case BlockCategory::Scene:      return spanish ? "Escena" : "Scene";
        case BlockCategory::Sensor:     return spanish ? "Sensores" : "Sensors";
        case BlockCategory::UI:         return spanish ? "UI & HUD" : "UI & HUD";
        case BlockCategory::Visual:     return spanish ? "Efectos" : "Effects";
        case BlockCategory::Audio:      return spanish ? "Audio" : "Audio";
        case BlockCategory::Control:    return spanish ? "Control" : "Control";
        case BlockCategory::Logic:      return spanish ? "Logica" : "Logic";
        case BlockCategory::Data:       return spanish ? "Datos" : "Data";
        case BlockCategory::Gameplay:   return spanish ? "Sandbox" : "Sandbox";
        case BlockCategory::Paimbnails: return spanish ? "Paimbnails" : "Paimbnails";
        case BlockCategory::Math:       return spanish ? "Matematica" : "Math";
        case BlockCategory::Text:       return spanish ? "Texto" : "Text";
        case BlockCategory::Color:      return spanish ? "Color" : "Color";
    }
    return "Other";
}

CategoryColor categoryColor(BlockCategory cat) {
    switch (cat) {
        case BlockCategory::Event:      return {250, 200, 60};
        case BlockCategory::Scene:      return {110, 225, 160};
        case BlockCategory::Sensor:     return {80, 175, 250};
        case BlockCategory::UI:         return {175, 120, 250};
        case BlockCategory::Visual:     return {250, 100, 180};
        case BlockCategory::Audio:      return {250, 150, 70};
        case BlockCategory::Control:    return {245, 170, 50};
        case BlockCategory::Logic:      return {90, 210, 110};
        case BlockCategory::Data:       return {240, 95, 95};
        case BlockCategory::Gameplay:   return {250, 115, 70};
        case BlockCategory::Paimbnails: return {80, 225, 230};
        case BlockCategory::Math:       return {60, 200, 180};
        case BlockCategory::Text:       return {190, 160, 250};
        case BlockCategory::Color:      return {255, 130, 220};
    }
    return {180, 180, 180};
}

std::vector<std::string> capabilityNames(uint32_t caps) {
    std::vector<std::string> names;
    if (caps & CAP_UI_OVERLAY)       names.emplace_back("ui.overlay");
    if (caps & CAP_UI_MENU_BUTTON)   names.emplace_back("ui.menu_button");
    if (caps & CAP_SCENE_ASSETS)     names.emplace_back("scene.assets");
    if (caps & CAP_VISUAL_FX)        names.emplace_back("visual.fx");
    if (caps & CAP_AUDIO_PLAY)       names.emplace_back("audio.play");
    if (caps & CAP_AUDIO_MIX)        names.emplace_back("audio.mix");
    if (caps & CAP_GAMEPLAY_READ)    names.emplace_back("gameplay.read");
    if (caps & CAP_STORAGE_LOCAL)    names.emplace_back("storage.local");
    if (caps & CAP_PAIMON_ECOSYSTEM) names.emplace_back("paimon.ecosystem");
    if (caps & CAP_INPUT_HOTKEY)     names.emplace_back("input.hotkey");
    if (caps & CAP_GAMEPLAY_SANDBOX) names.emplace_back("gameplay.sandbox");
    if (caps & CAP_MOD_BRIDGE)       names.emplace_back("mods.bridge");
    return names;
}

bool capabilitiesRequireSafeMode(uint32_t caps) {
    return (caps & CAP_GAMEPLAY_SANDBOX) != 0;
}

uint64_t eventBitForKind(std::string_view kind) {
    if (auto const* def = findBlockDef(kind)) {
        return def->eventBit;
    }
    return EVT_NONE;
}

} // namespace paimon::mods
