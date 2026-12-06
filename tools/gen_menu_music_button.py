"""Generates resources/paim_menuMusic_button.png: the main menu music player button.

A GD cube (default green and cyan colors) wearing gold headphones, slightly tilted, on a violet
circle base. Violet stands out on the green and blue menu backgrounds and sits well next to the
blue and gold Daily chest.

The base is Geode's small blue circle blank recolored to violet (outline and white rim keep
their color), so the button has the same size and shading as the other GD circle buttons.

Run from the repo root: python tools/gen_menu_music_button.py [--preview preview.png]
Reads $GEODE_SDK/loader/resources/blanks/baseCircle_Small_Blue.png.
"""
import colorsys
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
from gen_gd_ui_icons import OUT, S, canvas, gold_part  # noqa: E402
from gen_garage_icons import BLACK, solid  # noqa: E402
from gen_hub_icons import R, arc_points, dilate, paint, part, stroke  # noqa: E402

NAME = "paim_menuMusic_button.png"

BAND = solid((255, 255, 255), (196, 212, 226), (60, 80, 110))
CUBE_BODY = solid((190, 255, 90), (110, 230, 0), (30, 100, 0))
CUBE_FACE = solid((170, 255, 255), (0, 225, 255), (0, 90, 120))
TILT = 8   # degrees counter-clockwise, like the cubes in GD artwork

# blue blank body: hue of the light upper half and of the darker lower half
BLUE_HUE_TOP, BLUE_HUE_BOTTOM = 191 / 360, 201 / 360
BLUE_S, BLUE_V = 0.93, 0.99
# violet (hue, saturation, value) for the same two halves
VIOLET_TOP = (275 / 360, 0.62, 1.00)
VIOLET_BOTTOM = (268 / 360, 0.75, 0.92)
TOP_FRACTION = 0.65   # CircleButtonSprite fits its top into 65% of the base


def make_glyph():
    img = canvas()
    # headband over the cube, its ends hidden under the ear cups
    part(img, stroke(arc_points(128, 126, 96, 180, 360, 64), 22), BAND)

    # classic icon 1: square body with the inner square
    part(img, R(46, 72, 210, 236, 14), CUBE_BODY)
    face = R(92, 118, 164, 190, 6)
    paint(img, dilate(face, 7 * S), BLACK)
    CUBE_FACE(img, face)

    for cup in ((14, 102, 60, 180), (196, 102, 242, 180)):
        part(img, R(*cup, 22), gold_part)
    return img.rotate(TILT, Image.BICUBIC)


def violet_base():
    sdk = os.environ.get("GEODE_SDK")
    if not sdk:
        raise SystemExit("GEODE_SDK is not set")
    base = Image.open(os.path.join(sdk, "loader", "resources", "blanks", "baseCircle_Small_Blue.png")).convert("RGBA")
    px = base.load()
    for y in range(base.height):
        for x in range(base.width):
            r, g, b, a = px[x, y]
            if a == 0:
                continue
            h, s, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
            if s <= 0.0:
                continue
            t = min(max((h - BLUE_HUE_TOP) / (BLUE_HUE_BOTTOM - BLUE_HUE_TOP), 0.0), 1.0)
            th, ts, tv = (VIOLET_TOP[i] + (VIOLET_BOTTOM[i] - VIOLET_TOP[i]) * t for i in range(3))
            nr, ng, nb = colorsys.hsv_to_rgb(th, min(1.0, s / BLUE_S * ts), min(1.0, v / BLUE_V * tv))
            px[x, y] = (round(nr * 255), round(ng * 255), round(nb * 255), a)
    return base


def make_button():
    base = violet_base()
    side = round(base.width * TOP_FRACTION)
    top = make_glyph().resize((side, side), Image.LANCZOS)
    # the blank is taller than wide because of its drop shadow; center on the circle itself
    center = base.width / 2
    base.alpha_composite(top, (round(center - side / 2), round(center - side / 2)))
    return base


def preview(button, path):
    """The button at twice the in-game size over the green and blue menu backgrounds."""
    cell = 140
    sheet = Image.new("RGBA", (cell * 2, cell), (0, 0, 0, 255))
    big = button.resize((button.width * 2 // 3, button.height * 2 // 3), Image.LANCZOS)
    for col, bg in enumerate(((33, 208, 0), (0, 102, 255))):
        tile = Image.new("RGBA", (cell, cell), bg + (255,))
        tile.alpha_composite(big, ((cell - big.width) // 2, (cell - big.height) // 2))
        sheet.paste(tile, (col * cell, 0))
    sheet.save(path)
    print("wrote", path)


if __name__ == "__main__":
    button = make_button()
    out = os.path.join(OUT, NAME)
    button.save(out, optimize=True)
    print("wrote", os.path.normpath(out))
    if "--preview" in sys.argv:
        preview(button, sys.argv[sys.argv.index("--preview") + 1])
