"""Generates resources/paim_pause_tools.png: the glyph of the pause menu button that groups
every Paimbnails pause tool (death VFX, death SFX, progress bar...).

Four small GD circle buttons in a 2x2 grid, in the colors of the tools inside, so it reads
as "more buttons in here". The glyph is the top of a Geode CircleButtonSprite.

Run from the repo root: python tools/gen_pause_tools_icon.py [--preview preview.png]
--preview draws it on a few Geode circle bases over the dimmed pause background.
"""
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
from gen_gd_ui_icons import OUT, S, canvas, gold_part  # noqa: E402
from gen_garage_icons import BLACK, solid  # noqa: E402
from gen_hub_icons import RIM, C, D, dilate, paint, part  # noqa: E402

NAME = "paim_pause_tools.png"

PURPLE = solid((215, 150, 255), (140, 70, 230), (60, 20, 120))
AQUA = solid((120, 240, 255), (0, 165, 235), (0, 70, 130))
GREEN = solid((190, 255, 90), (70, 200, 30), (20, 90, 0))
RING = solid((255, 255, 255), (205, 222, 232), (90, 110, 130))


def mini_button(img, cx, cy, painter):
    """A tiny GD circle button: black outline, white rim, colored body with a gloss dot."""
    outer = C(cx, cy, 50)
    paint(img, dilate(outer, RIM * S), BLACK)
    RING(img, D(outer, C(cx, cy, 40)))
    body = C(cx, cy, 40)
    paint(img, D(dilate(body, 4 * S), body), BLACK)
    painter(img, body)
    paint(img, C(cx - 14, cy - 15, 9), (255, 255, 255), 0.75)


def make_glyph():
    img = canvas()
    for (cx, cy), painter in (((70, 70), PURPLE), ((186, 70), AQUA),
                              ((70, 186), GREEN), ((186, 186), gold_part)):
        mini_button(img, cx, cy, painter)
    return img.resize((256, 256), Image.LANCZOS)


def preview(glyph, path):
    blanks = os.path.join(os.environ.get("GEODE_SDK", ""), "loader", "resources", "blanks")
    colors = ("Green", "Gray", "Blue", "DarkPurple", "Pink")
    cell = 120
    sheet = Image.new("RGBA", (cell * len(colors), cell), (34, 38, 58, 255))
    for i, color in enumerate(colors):
        base = Image.open(os.path.join(blanks, f"baseCircle_Medium_{color}.png")).convert("RGBA")
        side = round(base.width * 0.65)
        base.alpha_composite(glyph.resize((side, side), Image.LANCZOS),
                             ((base.width - side) // 2, (base.width - side) // 2))
        small = base.resize((base.width // 2, base.height // 2), Image.LANCZOS)
        sheet.alpha_composite(small, (i * cell + (cell - small.width) // 2, (cell - small.height) // 2))
    sheet.save(path)
    print("wrote", path)


if __name__ == "__main__":
    glyph = make_glyph()
    out = os.path.join(OUT, NAME)
    glyph.save(out, optimize=True)
    print("wrote", os.path.normpath(out))
    if "--preview" in sys.argv:
        preview(glyph, sys.argv[sys.argv.index("--preview") + 1])
