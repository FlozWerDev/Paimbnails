"""Static checks: Quick Control dock reachable from pause/gameplay + Alt-scroll system volume."""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def main() -> None:
    manifest = json.loads(read("mod.json"))
    settings = manifest["settings"]

    # 1. New settings exist with the expected defaults.
    dock_key = settings["status-dock-keybind"]
    assert dock_key["type"] == "keybind", "status-dock-keybind must be a keybind"
    assert dock_key["default"] == "Ctrl+Alt+C", f"unexpected dock keybind default: {dock_key['default']}"
    assert "status-dock-pause-button" not in settings, "the pause-menu button was removed; the pill is the entry point"
    assert settings["status-dock-auto-pause"]["default"] is True
    assert settings["volume-system-mod-game"]["default"] == "Alt"
    assert settings["volume-system-mod-editor"]["default"] == "Alt"

    # 2. Every new keybind is registered in the extended-keybind lists.
    ext = read("src/utils/ExtendedKeybind.cpp")
    assert '"status-dock-keybind"' in ext
    assert '"volume-system-mod-game"' in ext
    assert '"volume-system-mod-editor"' in ext

    # 3. ManagerCut lists every mod.json keybind (also enforced by android_gestures test).
    manager = read("src/features/keybinds/ui/ManagerCutPopup.cpp")
    for key in ("status-dock-keybind", "volume-system-mod-game", "volume-system-mod-editor"):
        assert f'"{key}"' in manager, f"ManagerCutPopup missing '{key}'"

    # 4. Dock exposes a panel API and the overlay toggles it in any layer.
    header = read("src/features/status-dock/StatusDock.hpp")
    for fn in ("findDockIn", "dockPanelOpen", "setDockPanelOpen", "toggleDockAnywhere"):
        assert fn in header, f"StatusDock.hpp missing {fn}"
    overlay = read("src/features/status-dock/StatusDockOverlay.cpp")
    assert '"status-dock-keybind"' in overlay, "overlay must listen to the dock keybind"
    assert "pauseGame(true)" in overlay, "overlay must auto-pause during gameplay"
    assert "onResume(nullptr)" in overlay, "overlay must resume when it paused"
    assert '"status-dock-auto-pause"' in overlay

    # 5. PauseLayer hosts the touch pill only (no extra button); the level
    # screen stays vanilla: no proactive pill, and the keybind skips it too.
    pause = read("src/hooks/PauseLayer.cpp")
    assert "paimon::statusdock::createDock()" in pause
    assert "status-dock-button" not in pause and "onControlCenter" not in pause
    assert not (ROOT / "src/features/status-dock/hooks/LevelInfoLayerStatusDock.cpp").exists()
    overlay = read("src/features/status-dock/StatusDockOverlay.cpp")
    assert "getChildByType<LevelInfoLayer>(0)" in overlay, "dock must not appear on the level screen"
    dock_cpp = read("src/features/status-dock/StatusDock.cpp")
    assert "mirrorLevelInfoUi" not in dock_cpp
    assert "m_ephemeralAge" in dock_cpp, "scene-attached dock must not float over running gameplay"

    # 6. Volume scroll gained a System channel driven by DeviceStatus.
    manager_cpp = read("src/features/volume-scroll/services/VolumeScrollManager.cpp")
    assert "VolumeKind::System" in manager_cpp
    assert "readSystemVolume" in manager_cpp and "writeSystemVolume" in manager_cpp
    hook = read("src/features/volume-scroll/hooks/VolumeScrollHook.cpp")
    assert "volume-system-mod-game" in hook and "volume-system-mod-editor" in hook
    assert "systemVolumeAvailable()" in hook, "system channel must require an available mixer"

    print("statusdock_overlay_regression: OK")


if __name__ == "__main__":
    main()
