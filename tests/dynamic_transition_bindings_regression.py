"""Validate native hook availability and the complete UI inventory without building."""

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path
from build_paths import (
    bindings_directory as resolve_bindings_directory,
    build_directory as resolve_build_directory,
    strip_inactive_platform_blocks,
    target_platform,
)

from audit_dynamic_transition_bindings import ROOT, collect, inventory, markdown


def blocks(source):
    for match in re.finditer(r'class \$modify\(\w+,\s*(\w+)\)\s*\{', source):
        depth, end = 1, match.end()
        while depth and end < len(source):
            depth += (source[end] == "{") - (source[end] == "}")
            end += 1
        yield match[1], source[match.end():end - 1]


def run(build_arg=None):
    build = resolve_build_directory(build_arg)
    directory = resolve_bindings_directory(build)
    classes, _ = collect(directory)
    generated = build / "bindings/bindings/Geode/modify"
    platform = target_platform(build)
    hooks = defaultdict(list)
    count = 0
    for path in (
        ROOT / "src/features/transitions/hooks/DynamicTransitionPanelHook.cpp",
        ROOT / "src/features/transitions/hooks/DynamicTransitionKeyboardHook.cpp",
        ROOT / "src/features/transitions/hooks/TransitionHook.cpp",
        ROOT / "src/hooks/DynamicPopupHook.cpp",
    ):
        source = path.read_text(encoding="utf-8-sig")
        source = strip_inactive_platform_blocks(source, platform)
        for name, body in blocks(source):
            qualified = name if name in classes else f"cocos2d::{name}"
            assert qualified in classes, f"Unknown native class: {qualified}"
            methods = {method["name"]: method for method in classes[qualified]["methods"]}
            for method in re.findall(r'^    (?:bool|void) (\w+)\(', body, re.M):
                if method not in ("show", "showLayer", "hideLayer", "animateInRandomSide",
                                  "dispatchKeyboardMSG", "dispatchKeypadMSG", "addChild",
                                  "removeChild", "removeAllChildrenWithCleanup",
                                  "replaceScene", "pushScene", "popScene",
                                  "popSceneWithTransition"):
                    continue
                assert method in methods, f"Missing binding: {qualified}::{method}"
                header = (generated / f"{name}.hpp").read_text()
                assert re.search(rf'GEODE_APPLY_MODIFY_FOR_FUNCTION\([^\n]*, {method},', header), \
                    f"Unhookable Windows method: {qualified}::{method}"
                match = re.search(r'\bwin (0x[\da-f]+)\b', methods[method]["bindings"])
                if match:
                    hooks[match[1]].append(f"{qualified}::{method}")
                count += 1
    duplicates = {address: names for address, names in hooks.items() if len(names) > 1}
    assert not duplicates, f"Duplicate hooks on shared native addresses: {duplicates}"

    # EditorWindowPopup::show and EmotePickerPopup::show are tail-call stubs on
    # non-Windows targets (too short for TulipHook trampolines), so
    # DynamicTransitionPanelHook.cpp hooks them only under GEODE_IS_WINDOWS.
    windows_only_popup_shows = {"EditorWindowPopup", "EmotePickerPopup"}
    popup_shows = {
        re.search(r'\bwin (0x[\da-f]+)\b', method["bindings"])[1]
        for item in inventory(directory)["classes"]
        if item["family"] == "popup"
        and (platform == "win" or item["name"] not in windows_only_popup_shows)
        for method in item["methods"] if method["name"] == "show" and
        re.search(r'\bwin (0x[\da-f]+)\b', method["bindings"])
    }
    assert popup_shows <= hooks.keys(), f"Uncovered native popup show implementations: {popup_shows - hooks.keys()}"

    data = inventory(directory)
    saved = json.loads((ROOT / "docs/DYNAMIC_TRANSITION_BINDINGS.json").read_text())
    # Hashes identify the bindings contents; their build/cache locations may differ.
    for snapshot in (data, saved):
        for item in snapshot["classes"]:
            item["source"] = Path(item["source"].replace("\\", "/")).name
    assert data == saved, "The UI inventory is out of date"
    assert markdown(data) == (ROOT / "docs/DYNAMIC_TRANSITION_BINDINGS.md").read_text()
    families = {item["name"]: item["family"] for item in data["classes"]}
    for name, expected in {
        "MoreOptionsLayer": "popup", "SetupTriggerPopup": "popup", "ProfilePage": "popup",
        "OptionsLayer": "dropdown", "EndLevelLayer": "dropdown", "RetryLevelLayer": "dropdown",
        "PauseLayer": "blocking", "DialogLayer": "dialog", "SlideInLayer": "dropdown",
        "LevelBrowserLayer": "browser_overlay", "GJGarageLayer": "scene", "LevelEditorLayer": "game_editor",
    }.items():
        assert families[name] == expected, f"Incorrect UI family for {name}"
    assert data["candidate_count"] == len(families)
    print(f'Dynamic Transition bindings checks passed ({count} hooks, {len(popup_shows)} native popup show implementations, '
          f'{data["candidate_count"]} inventoried candidates).')


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path)
    run(parser.parse_args().build_dir)
