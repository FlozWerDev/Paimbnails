"""Generates resources/paim_ui_viewThumb.png: the glyph of the "view thumbnail" buttons
(level info screen and The Tower levels).

A tilted photo of a GD level, cube jumping over a spike on the blue default background and
ground, with a second photo behind it for the gallery. The glyph is the top of a Geode
CircleButtonSprite, so it has no base of its own.

Run from the repo root: python tools/gen_thumb_view_icon.py [--preview preview.png]
--preview draws it on Geode's green circle base at about twice the in-game size.
"""
import os
import sys

from PIL import Image, ImageChops

sys.path.insert(0, os.path.dirname(__file__))
from gen_gd_ui_icons import OUT, S, canvas, fill  # noqa: E402
from gen_garage_icons import BLACK, WHITE_BOTTOM, WHITE_TOP, solid  # noqa: E402
from gen_hub_icons import RIM, I, P, R, dilate, paint, part  # noqa: E402

NAME = "paim_ui_viewThumb.png"

CARD = solid((255, 255, 255), (205, 222, 232), (90, 110, 130))
BACK_CARD = solid((255, 236, 120), (255, 176, 30), (150, 80, 0))
BG_TOP, BG_BOTTOM = (90, 170, 255), (30, 90, 235)          # GD default background blue
GROUND_TOP, GROUND_BOTTOM = (20, 80, 220), (8, 44, 150)    # GD default ground blue
CUBE_BODY = solid((190, 255, 90), (110, 230, 0), (30, 100, 0))
CUBE_FACE = solid((170, 255, 255), (0, 225, 255), (0, 90, 120))

FRONT_TILT = -7     # degrees counter-clockwise
BACK_TILT = 12
CARD_BOX = (22, 40, 234, 216)
PIC_BOX = (42, 60, 214, 196)
GROUND_Y = 160


def rotated(layer, deg, center):
    return layer.rotate(deg, Image.BICUBIC, center=(center[0] * S, center[1] * S))


def level_scene():
    """The level picture, drawn axis-aligned in the photo window."""
    img = canvas()
    pic = R(*PIC_BOX, 6)
    fill(img, pic, BG_TOP, BG_BOTTOM)

    # background squares, like the faint pattern of the default background
    for x, y in ((56, 74), (150, 70), (104, 96), (186, 104)):
        paint(img, I(pic, R(x, y, x + 20, y + 20, 3)), (255, 255, 255), 0.14)

    ground = I(pic, R(0, GROUND_Y, 256, 256))
    fill(img, ground, GROUND_TOP, GROUND_BOTTOM)
    for x in range(PIC_BOX[0] + 22, PIC_BOX[2], 34):
        paint(img, I(ground, R(x, GROUND_Y, x + 3, 256)), (0, 20, 90), 0.55)
    paint(img, I(pic, R(0, GROUND_Y - 2, 256, GROUND_Y + 3)), (255, 255, 255))

    # spike: black with the white outline of the default spikes
    spike = P([(140, GROUND_Y - 1), (168, GROUND_Y - 52), (196, GROUND_Y - 1)])
    paint(img, I(pic, dilate(spike, 4 * S)), (255, 255, 255))
    fill(img, spike, (60, 60, 72), (0, 0, 0))

    # cube mid-jump, rotated like in gameplay
    cube = canvas()
    cx, cy, half = 96, 108, 28
    body = R(cx - half, cy - half, cx + half, cy + half, 5)
    part(cube, body, CUBE_BODY, 6)
    face = R(cx - 12, cy - 12, cx + 12, cy + 12, 2)
    paint(cube, dilate(face, 4 * S), BLACK)
    CUBE_FACE(cube, face)
    cube = rotated(cube, -24, (cx, cy))
    img.alpha_composite(cube)

    # jump trail behind the cube
    for i, (x, y, r) in enumerate(((60, 144, 6), (52, 152, 5), (46, 158, 4))):
        dot = R(x - r, y - r, x + r, y + r, r)
        paint(img, I(pic, dot), (255, 255, 255), 0.75 - i * 0.18)

    img.putalpha(ImageChops.multiply(img.getchannel("A"), pic))
    return img


def card_layer(painter, with_scene):
    layer = canvas()
    card = R(*CARD_BOX, 16)
    part(layer, card, painter, RIM)
    if with_scene:
        hole = R(*PIC_BOX, 6)
        paint(layer, dilate(hole, 5 * S), BLACK)
        layer.alpha_composite(level_scene())
    return layer


def make_glyph():
    img = canvas()
    center = ((CARD_BOX[0] + CARD_BOX[2]) / 2, (CARD_BOX[1] + CARD_BOX[3]) / 2)
    back = rotated(card_layer(BACK_CARD, False), BACK_TILT, center)
    img.alpha_composite(ImageChops.offset(back, 6 * S, -10 * S))
    img.alpha_composite(rotated(card_layer(CARD, True), FRONT_TILT, center))
    return img.resize((256, 256), Image.LANCZOS)


def preview(glyph, path):
    blank = os.path.join(os.environ.get("GEODE_SDK", ""), "loader", "resources", "blanks",
                         "baseCircle_Medium_Green.png")
    base = Image.open(blank).convert("RGBA")
    side = round(base.width * 0.65)
    top = glyph.resize((side, side), Image.LANCZOS)
    base.alpha_composite(top, ((base.width - side) // 2, (base.width - side) // 2))
    sheet = Image.new("RGBA", (300, 160), (120, 76, 44, 255))
    big = base.resize((base.width * 2 // 3, base.height * 2 // 3), Image.LANCZOS)
    small = base.resize((base.width // 3, base.height // 3), Image.LANCZOS)
    sheet.alpha_composite(big, (16, (160 - big.height) // 2))
    sheet.alpha_composite(small, (200, (160 - small.height) // 2))
    sheet.save(path)
    print("wrote", path)


if __name__ == "__main__":
    glyph = make_glyph()
    out = os.path.join(OUT, NAME)
    glyph.save(out, optimize=True)
    print("wrote", os.path.normpath(out))
    if "--preview" in sys.argv:
        preview(glyph, sys.argv[sys.argv.index("--preview") + 1])
