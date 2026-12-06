"""Shared drawing vocabulary for the PaiForge block icons (resources/paim_blk_*.png).

Everything is drawn on a 256x256 unit grid (supersampled by S). The look matches the
paim_hub / paim_ui glyphs: black outline (RIM for main shapes, THIN for details), a vertical
color ramp and a bevel, done by part(img, mask, PAINTER, rim).

Badges sit in the bottom-right corner (center 194,194, radius about 46) and say what the
block does to the main object, so every category uses the same meaning per badge:
    badge_plus      add / create / insert / spawn
    badge_minus     subtract / remove one / decrease
    badge_x         delete / remove / clear / stop
    badge_pencil    set / write / edit
    badge_eye       get / read / show
    badge_check     exists / is true / ready
    badge_question  is ...? / ask
    badge_gear      settings
    badge_reset     reset / restore
    badge_arrow     move / go / send
    badge_globe     global
    badge_save      save / persist
Draw the main object first, then the badge, so the badge outline cuts into it cleanly.
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from gen_gd_ui_icons import OUT, S, N, canvas, fill, paint, star_points  # noqa: E402,F401
from gen_hub_icons import (  # noqa: E402,F401
    BLACK, BLUE, BLURPLE, CYAN, DARK, GLOBE, GOLD, GRAY, GREEN, ORANGE, PINK, PURPLE, RED,
    RIM, ROW, SILVER, THIN, TWITCH, WHITE, WHITE_BOTTOM, WHITE_TOP, WOOD,
    C, D, E, I, P, R, U, arc_points, arrow, arrow_head, axis_poly, blank, dilate, eighth_note,
    erode, flat, four_star, gear_mask, glyph, oval, part, person, pencil, ramp, scene_in,
    sc, stroke, _draw,
)
from gen_garage_icons import solid  # noqa: E402,F401

K = 1 / math.sqrt(2)

# extra painters (top, body, shade)
YELLOW = solid((255, 250, 150), (255, 210, 30), (150, 100, 0))
TEAL = solid((140, 255, 230), (20, 190, 170), (0, 80, 70))
LIME = solid((230, 255, 140), (160, 230, 40), (60, 110, 0))
NAVY = solid((120, 140, 230), (40, 55, 150), (10, 15, 70))
BROWN = solid((220, 170, 120), (150, 95, 50), (70, 40, 15))
INK = (40, 44, 56)          # dark detail color (clock hands, text on white)
SKY = ((120, 240, 255), (0, 165, 235))   # ramp for screens / cyan faces


# ---- shared motifs -------------------------------------------------------------------------

def cube(img, x0, y0, x1, y1, painter=ORANGE, rim=THIN + 2):
    """GD cube: colored body with a cyan inner face."""
    part(img, R(x0, y0, x1, y1, (x1 - x0) * 0.12), painter, rim)
    w = x1 - x0
    face = R(x0 + w * 0.3, y0 + w * 0.3, x1 - w * 0.3, y1 - w * 0.3, w * 0.05)
    paint(img, dilate(face, 4 * S), BLACK)
    fill(img, face, *SKY)


def globe(img, cx, cy, r):
    g = C(cx, cy, r)
    part(img, g, GLOBE)
    w = max(5, r * 0.09)
    lines = U(
        stroke([(cx - r, cy), (cx + r, cy)], w),
        stroke([(cx, cy - r), (cx, cy + r)], w),
        stroke([(cx - r, cy - r * 0.48), (cx + r, cy - r * 0.48)], w),
        stroke([(cx - r, cy + r * 0.48), (cx + r, cy + r * 0.48)], w),
        D(E(cx - r * 0.53, cy - r, cx + r * 0.53, cy + r), E(cx - r * 0.44, cy - r * 0.91, cx + r * 0.44, cy + r * 0.91)),
    )
    paint(img, I(lines, erode(g, 2 * S)), (255, 255, 255), 0.85)


def waves(img, cx, cy, radii, spans, painter, w=16):
    """Concentric arcs (broadcast, sound). spans: list of (start, end) screen angles."""
    for r in radii:
        for a0, a1 in spans:
            part(img, stroke(arc_points(cx, cy, r, a0, a1, 20), w), painter, THIN)


def film(img):
    """Film frame; returns the screen mask so callers can draw inside it."""
    part(img, R(14, 26, 242, 230, 18), DARK)
    for i in range(6):
        x = 30 + i * 35
        for y in (36, 202):
            paint(img, R(x, y, x + 20, y + 18, 5), (220, 226, 236))
    screen = R(30, 64, 226, 192, 10)
    paint(img, dilate(screen, 5 * S), BLACK)
    fill(img, screen, (70, 150, 255), (30, 70, 200))
    return screen


def window(img, box, bar_painter, rows=True):
    """App window with a colored title bar; returns the content mask."""
    x0, y0, x1, y1 = box
    win = R(x0, y0, x1, y1, 16)
    part(img, win, WHITE)
    bar = I(win, R(0, 0, 256, y0 + 30))
    bar_painter(img, bar)
    paint(img, I(win, R(0, y0 + 28, 256, y0 + 34)), BLACK)
    if rows:
        for i, y in enumerate((y0 + 48, y0 + 70)):
            if y + 12 < y1 - 10:
                paint(img, R(x0 + 16, y, x1 - 16 - i * 24, y + 12, 6), ROW)
    return I(win, R(0, y0 + 34, 256, 256))


def screen(img, box=(14, 30, 242, 206), stand=True):
    """Monitor / game screen; returns the inner display mask (filled dark blue)."""
    x0, y0, x1, y1 = box
    if stand:
        part(img, R((x0 + x1) / 2 - 22, y1 - 4, (x0 + x1) / 2 + 22, y1 + 22, 4), GRAY, THIN)
        part(img, R((x0 + x1) / 2 - 56, y1 + 16, (x0 + x1) / 2 + 56, y1 + 34, 8), GRAY, THIN)
    part(img, R(x0, y0, x1, y1, 18), DARK)
    disp = R(x0 + 16, y0 + 16, x1 - 16, y1 - 16, 8)
    paint(img, dilate(disp, 4 * S), BLACK)
    fill(img, disp, (70, 150, 255), (30, 70, 200))
    return disp


def text_glyph(img, text, size, center, painter=GOLD, rim=RIM):
    """Bold glyph(s) with the black outline (numbers, letters, operators)."""
    mark = glyph(text, size, center)
    paint(img, dilate(mark, rim * S), BLACK)
    painter(img, mark)
    return mark


def ink_glyph(img, text, size, center, rgb=INK):
    """Flat dark glyph without outline, for text printed on a white/light surface."""
    mark = glyph(text, size, center)
    paint(img, mark, rgb)
    return mark


def card(img, box=(14, 22, 206, 214), painter=WHITE, rows=3):
    """White paper / label card with gray text rows."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, 18), painter)
    h = (y1 - y0)
    for i in range(rows):
        y = y0 + 26 + i * (h - 40) / max(rows, 1)
        paint(img, R(x0 + 22, y, x1 - 22 - (i % 2) * 34, y + 14, 7), ROW)


def bubble(img, box=(14, 20, 240, 176), painter=WHITE, tail="left"):
    """Speech bubble; returns its mask."""
    x0, y0, x1, y1 = box
    if tail == "left":
        t = P([(x0 + 40, y1 - 20), (x0 + 26, y1 + 54), (x0 + 104, y1 - 6)])
    else:
        t = P([(x1 - 40, y1 - 20), (x1 - 26, y1 + 54), (x1 - 104, y1 - 6)])
    m = U(R(x0, y0, x1, y1, 40), t)
    part(img, m, painter)
    return m


def box_var(img, box=(18, 40, 200, 216), painter=ORANGE, label=None):
    """A variable: an orange crate/box (the 'variable' motif). Optional short label."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, 16), painter)
    lid = I(R(x0, y0, x1, y1, 16), R(0, 0, 256, y0 + (y1 - y0) * 0.26))
    paint(img, lid, (255, 255, 255), 0.25)
    paint(img, I(R(x0, y0 + (y1 - y0) * 0.26 - 3, x1, y0 + (y1 - y0) * 0.26 + 3), R(x0, y0, x1, y1, 16)), BLACK, 0.8)
    if label:
        ink_glyph(img, label, int((y1 - y0) * 0.5), ((x0 + x1) / 2, y0 + (y1 - y0) * 0.62), (90, 40, 0))


def list_stack(img, x0=18, y0=22, x1=196, n=4, h=40, gap=10, painter=TEAL):
    """A list: stacked rounded rows with index dots (the 'list' motif)."""
    for i in range(n):
        y = y0 + i * (h + gap)
        part(img, R(x0, y, x1, y + h, 12), painter, THIN + 1)
        paint(img, C(x0 + 22, y + h / 2, 7), (255, 255, 255), 0.85)
        paint(img, R(x0 + 40, y + h / 2 - 5, x1 - 20 - (i % 2) * 30, y + h / 2 + 5, 5), (255, 255, 255), 0.6)


def dice(img, cx, cy, half, painter=WHITE, pips=5):
    part(img, R(cx - half, cy - half, cx + half, cy + half, half * 0.3), painter)
    o = half * 0.5
    spots = {1: [(0, 0)], 2: [(-1, -1), (1, 1)], 3: [(-1, -1), (0, 0), (1, 1)],
             4: [(-1, -1), (1, -1), (-1, 1), (1, 1)], 5: [(-1, -1), (1, -1), (0, 0), (-1, 1), (1, 1)],
             6: [(-1, -1), (1, -1), (-1, 0), (1, 0), (-1, 1), (1, 1)]}[pips]
    for dx, dy in spots:
        paint(img, C(cx + dx * o, cy + dy * o, half * 0.15), INK)


def speaker(img, x=16, cy=128, scale=1.0, painter=WHITE):
    s = scale
    m = U(R(x, cy - 38 * s, x + 56 * s, cy + 38 * s, 10 * s),
          P([(x + 42 * s, cy - 36 * s), (x + 108 * s, cy - 90 * s), (x + 108 * s, cy + 90 * s), (x + 42 * s, cy + 36 * s)]))
    part(img, m, painter)
    return m


def clock(img, cx, cy, r, painter=WHITE, hands=((0, 0.62), (100, 0.48))):
    part(img, C(cx, cy, r), painter)
    for deg, ln in hands:
        a = math.radians(deg - 90)
        paint(img, stroke([(cx, cy), (cx + r * ln * math.cos(a), cy + r * ln * math.sin(a))], max(8, r * 0.17)), INK)
    paint(img, C(cx, cy, max(6, r * 0.14)), (225, 35, 35))


def toggle(img, box=(18, 82, 238, 174), on=True):
    x0, y0, x1, y1 = box
    h = y1 - y0
    part(img, R(x0, y0, x1, y1, h / 2), GREEN if on else GRAY)
    kx = x1 - h / 2 if on else x0 + h / 2
    part(img, C(kx, (y0 + y1) / 2, h / 2 - 12), WHITE, THIN + 2)


def slider(img, y=128, x0=22, x1=234, knob=150):
    part(img, R(x0, y - 14, x1, y + 14, 14), DARK)
    paint(img, R(x0 + 8, y - 6, knob, y + 6, 6), (120, 230, 80))
    part(img, C(knob, y, 34), GOLD)


def swatch_wheel(img, cx, cy, r, colors=((255, 70, 90), (255, 170, 40), (255, 230, 60),
                                         (90, 220, 80), (40, 200, 255), (170, 90, 255))):
    """Color wheel made of pie slices with the black outline."""
    disk = C(cx, cy, r)
    paint(img, dilate(disk, RIM * S), BLACK)
    n = len(colors)
    for i, rgb in enumerate(colors):
        a0 = -90 + i * 360 / n
        wedge = _draw(lambda d, a=a0: d.pieslice(((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S),
                                                 a, a + 360 / n + 0.5, fill=255))
        top = tuple(min(255, v + 60) for v in rgb)
        fill(img, I(wedge, disk), top, rgb)


def sparkle(img, cx, cy, r, painter=GOLD, rim=THIN + 2):
    part(img, four_star(cx, cy, r), painter, rim)


def paimon_face(img, cx=128, cy=128, r=100):
    """Paimon (the mod mascot) simplified: white round head, dark hair fringe, gold halo star."""
    part(img, C(cx, cy + r * 0.08, r * 0.86), solid((255, 248, 240), (255, 226, 210), (150, 100, 90)))
    hair = U(I(C(cx, cy - r * 0.1, r * 0.9), R(0, 0, 256, cy - r * 0.05)),
             P([(cx - r * 0.86, cy - r * 0.1), (cx - r * 0.5, cy + r * 0.25), (cx - r * 0.2, cy - r * 0.1)]),
             P([(cx + r * 0.86, cy - r * 0.1), (cx + r * 0.5, cy + r * 0.25), (cx + r * 0.2, cy - r * 0.1)]))
    part(img, hair, solid((255, 255, 255), (230, 236, 245), (120, 130, 150)), THIN)
    for ex in (-0.34, 0.34):
        eye = E(cx + ex * r - r * 0.13, cy + r * 0.12, cx + ex * r + r * 0.13, cy + r * 0.42)
        paint(img, eye, (60, 40, 120))
        paint(img, C(cx + ex * r - r * 0.04, cy + r * 0.2, r * 0.05), (255, 255, 255))
    part(img, P(star_points(cx + r * 0.6, cy - r * 0.72, r * 0.3, r * 0.13)), GOLD, THIN)


# ---- badges (bottom-right corner) ----------------------------------------------------------

BX, BY, BR = 194, 194, 46


def _disk(img, painter, cx=BX, cy=BY, r=BR):
    part(img, C(cx, cy, r), painter, THIN + 2)


def badge_plus(img, cx=BX, cy=BY, r=BR):
    _disk(img, GREEN, cx, cy, r)
    w = r * 0.3
    m = U(R(cx - w, cy - r * 0.62, cx + w, cy + r * 0.62, 5), R(cx - r * 0.62, cy - w, cx + r * 0.62, cy + w, 5))
    part(img, m, WHITE, 4)


def badge_minus(img, cx=BX, cy=BY, r=BR):
    _disk(img, ORANGE, cx, cy, r)
    w = r * 0.3
    part(img, R(cx - r * 0.62, cy - w, cx + r * 0.62, cy + w, 5), WHITE, 4)


def badge_x(img, cx=BX, cy=BY, r=BR):
    _disk(img, RED, cx, cy, r)
    a = r * 0.42
    m = U(stroke([(cx - a, cy - a), (cx + a, cy + a)], r * 0.36), stroke([(cx + a, cy - a), (cx - a, cy + a)], r * 0.36))
    part(img, m, WHITE, 4)


def badge_check(img, cx=BX, cy=BY, r=BR):
    _disk(img, GREEN, cx, cy, r)
    m = stroke([(cx - r * 0.45, cy + r * 0.02), (cx - r * 0.1, cy + r * 0.38), (cx + r * 0.5, cy - r * 0.36)], r * 0.32)
    part(img, m, WHITE, 4)


def badge_question(img, cx=BX, cy=BY, r=BR):
    _disk(img, BLUE, cx, cy, r)
    text_glyph(img, "?", int(r * 1.5), (cx, cy + 2), WHITE, 4)


def badge_pencil(img, cx=BX, cy=BY, r=BR):
    _disk(img, BLUE, cx, cy, r)
    pencil(img, (cx - r * 0.5, cy + r * 0.5), (K, -K), r * 1.45, r * 0.24)


def badge_eye(img, cx=BX, cy=BY, r=BR):
    _disk(img, BLUE, cx, cy, r)
    eye = I(C(cx, cy + r * 0.62, r * 0.95), C(cx, cy - r * 0.62, r * 0.95))
    part(img, eye, WHITE, 4)
    paint(img, C(cx, cy, r * 0.26), INK)
    paint(img, C(cx - r * 0.08, cy - r * 0.09, r * 0.08), (255, 255, 255))


def badge_gear(img, cx=BX, cy=BY, r=BR):
    part(img, gear_mask(cx, cy, r, r * 0.74), SILVER)
    hole = C(cx, cy, r * 0.3)
    paint(img, dilate(hole, 5 * S), BLACK)
    fill(img, hole, (130, 140, 160), (70, 78, 95))


def badge_reset(img, cx=BX, cy=BY, r=BR):
    _disk(img, DARK, cx, cy, r)
    part(img, arrow(arc_points(cx, cy, r * 0.56, -60, 220, 24), r * 0.28, r * 0.33, r * 0.38), GREEN, 4)


def badge_arrow(img, cx=BX, cy=BY, r=BR, deg=0):
    _disk(img, GREEN, cx, cy, r)
    a = math.radians(deg)
    ux, uy = math.cos(a), math.sin(a)
    pts = [(cx - ux * r * 0.5, cy - uy * r * 0.5), (cx + ux * r * 0.1, cy + uy * r * 0.1)]
    part(img, arrow(pts, r * 0.3, r * 0.38, r * 0.4), WHITE, 4)


def badge_globe(img, cx=BX, cy=BY, r=BR):
    globe(img, cx, cy, r)


def badge_save(img, cx=BX, cy=BY, r=BR):
    """Floppy disk."""
    body = R(cx - r, cy - r, cx + r, cy + r, r * 0.18)
    part(img, body, BLUE, THIN + 2)
    paint(img, R(cx - r * 0.55, cy - r, cx + r * 0.45, cy - r * 0.3, 3), (220, 226, 236))
    paint(img, R(cx + r * 0.12, cy - r * 0.9, cx + r * 0.32, cy - r * 0.4, 2), INK)
    paint(img, R(cx - r * 0.65, cy + r * 0.1, cx + r * 0.65, cy + r * 0.85, 4), (255, 255, 255))
