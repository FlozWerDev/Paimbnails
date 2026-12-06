"""Math and Color reporter block icons. See common.py for the shared vocabulary."""
import math

from common import *  # noqa: F401,F403
from common import _draw


# ---- local helpers -------------------------------------------------------------------------

MAGENTA_P = solid((255, 150, 240), (235, 60, 200), (110, 0, 90))
BOARD = solid((70, 80, 110), (30, 34, 52), BLACK)


def curve(fn, x0, x1, steps=48):
    """Polyline of y = fn(x) sampled between x0 and x1."""
    return [(x0 + (x1 - x0) * i / steps, fn(x0 + (x1 - x0) * i / steps)) for i in range(steps + 1)]


def drop(cx, cy, r):
    """Liquid drop: a circle with a pointed top (tip at cy - 2r)."""
    return U(C(cx, cy, r), P([(cx - r * 0.866, cy - r * 0.5), (cx, cy - r * 2), (cx + r * 0.866, cy - r * 0.5)]))


def wedge(cx, cy, r, a0, a1):
    """Pie slice between screen angles a0..a1 (degrees, 0 = right, 90 = down)."""
    return _draw(lambda d: d.pieslice(((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S), a0, a1, fill=255))


def board(img, box=(14, 14, 242, 242), grid=4):
    """Dark plot board with faint grid lines; returns its mask."""
    x0, y0, x1, y1 = box
    m = R(x0, y0, x1, y1, 20)
    part(img, m, BOARD)
    lines = []
    for i in range(1, grid):
        x = x0 + (x1 - x0) * i / grid
        y = y0 + (y1 - y0) * i / grid
        lines += [R(x - 2, y0, x + 2, y1), R(x0, y - 2, x1, y + 2)]
    paint(img, I(U(*lines), erode(m, 4 * S)), (255, 255, 255), 0.16)
    return m


def tile(img, box, painter):
    part(img, R(*box, 22), painter)


def color_die(img, cx, cy, half, painter, pips=5):
    """Colored die with white pips."""
    part(img, R(cx - half, cy - half, cx + half, cy + half, half * 0.3), painter)
    o = half * 0.5
    spots = {3: [(-1, -1), (0, 0), (1, 1)], 4: [(-1, -1), (1, -1), (-1, 1), (1, 1)],
             5: [(-1, -1), (1, -1), (0, 0), (-1, 1), (1, 1)]}[pips]
    for dx, dy in spots:
        paint(img, C(cx + dx * o, cy + dy * o, half * 0.16), (255, 255, 255))


def rgb_painter(rgb):
    top = tuple(min(255, v + 70) for v in rgb)
    return ramp(top, rgb)


# ---- math ----------------------------------------------------------------------------------

def make_op(img):
    """Math (A op B): four tiles with the + - x / operators."""
    cells = (((16, 16, 122, 122), GREEN, "+"), ((134, 16, 240, 122), ORANGE, "\u2212"),
             ((16, 134, 122, 240), BLUE, "\u00d7"), ((134, 134, 240, 240), PURPLE, "\u00f7"))
    for box, painter, ch in cells:
        tile(img, box, painter)
        text_glyph(img, ch, 104, ((box[0] + box[2]) / 2, (box[1] + box[3]) / 2 + 2), WHITE, 5)


def make_unary(img):
    """Math fn: a blue tile with f(x)."""
    tile(img, (14, 40, 242, 216), BLUE)
    text_glyph(img, "f(x)", 104, (128, 126), WHITE, 6)


def make_lerp(img):
    """Interpolate: a line from A to B with a gold knob at T."""
    a, b = (50, 198), (206, 58)
    part(img, stroke([a, b], 22), WHITE)
    part(img, C(*a, 36), RED)
    part(img, C(*b, 36), BLUE)
    t = 0.58
    part(img, C(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, 28), GOLD, THIN + 2)


def make_clamp(img):
    """Clamp value: a gold ball held between two brackets."""
    for sx in (1, -1):
        x_out, x_in = 128 - sx * 100, 128 - sx * 62
        part(img, stroke([(x_in, 30), (x_out, 30), (x_out, 226), (x_in, 226)], 28), SILVER)
    part(img, C(128, 128, 46), GOLD)


def make_random(img):
    """Random between: a die above a min..max range bar."""
    dice(img, 128, 98, 78, WHITE, 5)
    part(img, R(18, 202, 238, 236, 17), DARK)
    for x in (34, 222):
        part(img, R(x - 9, 192, x + 9, 246, 6), GOLD, THIN)


def make_distance(img):
    """Distance: a ruler measuring between a red and a blue point."""
    p1, p2 = (44, 170), (184, 50)
    L = math.hypot(p2[0] - p1[0], p2[1] - p1[1])
    u = ((p2[0] - p1[0]) / L, (p2[1] - p1[1]) / L)
    body = axis_poly(p1, u, [(-14, 0), (L + 14, 0), (L + 14, 62), (-14, 62)])
    part(img, body, WOOD)
    ticks = []
    for i in range(1, 8):
        t = L * i / 8
        ticks.append(axis_poly(p1, u, [(t - 3, 4), (t + 3, 4), (t + 3, 28 if i % 2 else 40), (t - 3, 28 if i % 2 else 40)]))
    paint(img, I(U(*ticks), erode(body, 3 * S)), (110, 70, 30))
    part(img, C(*p1, 24), RED, THIN + 2)
    part(img, C(*p2, 24), BLUE, THIN + 2)


def make_sin_cos(img):
    """sin / cos: two crossing waves, gold and cyan."""
    sin_pts = curve(lambda x: 128 - 74 * math.sin((x - 28) / 200 * math.tau), 28, 228)
    cos_pts = curve(lambda x: 128 - 74 * math.cos((x - 28) / 200 * math.tau), 28, 228)
    part(img, stroke(cos_pts, 24), CYAN, THIN + 2)
    part(img, stroke(sin_pts, 24), GOLD, THIN + 2)


def make_remap(img):
    """Remap range: a short range stretched onto a long one."""
    part(img, arrow([(84, 92), (40, 154)], 16, 20, 22), WHITE, THIN)
    part(img, arrow([(172, 92), (216, 154)], 16, 20, 22), WHITE, THIN)
    part(img, R(70, 38, 186, 84, 22), GOLD)
    part(img, R(16, 180, 240, 226, 22), CYAN)
    part(img, C(140, 61, 14), PINK, THIN)
    part(img, C(178, 203, 14), PINK, THIN)


def make_number(img):
    """number: a bold gold 42."""
    text_glyph(img, "42", 168, (128, 130), GOLD)


def make_random_int(img):
    """Random integer: a big die with a whole-number tag."""
    dice(img, 108, 108, 88, WHITE, 6)
    part(img, C(194, 194, 48), GOLD, THIN + 2)
    ink_glyph(img, "7", 76, (194, 198), (90, 50, 0))


def make_atan2(img):
    """Angle of (x, y): axes with a vector and its angle arc."""
    o = (46, 206)
    tip = (206, 66)
    ang = math.degrees(math.atan2(tip[1] - o[1], tip[0] - o[0]))
    part(img, wedge(*o, 116, ang, 0), PINK, THIN)
    part(img, U(R(o[0] - 9, 22, o[0] + 9, o[1] + 9, 6), R(o[0] - 9, o[1] - 9, 236, o[1] + 9, 6)), WHITE)
    part(img, arrow([o, tip], 22, 26, 30), GOLD)


def make_round_to(img):
    """Round to decimals: an approx sign over .00 digits."""
    text_glyph(img, "\u2248", 150, (128, 74), CYAN)
    text_glyph(img, ".00", 116, (128, 182), GOLD)


def make_func(img):
    """Advanced function: a purple tile with ln and a sparkle."""
    tile(img, (14, 40, 224, 232), PURPLE)
    text_glyph(img, "ln", 130, (118, 136), WHITE, 6)
    sparkle(img, 202, 60, 38)


def make_wave(img):
    """Animated wave: a thick pink wave with a clock (changes over time)."""
    pts = curve(lambda x: 96 - 56 * math.sin((x - 34) / 125 * math.tau), 34, 222, 72)
    part(img, stroke(pts, 28), PINK)
    clock(img, 194, 196, 46, WHITE, ((0, 0.6), (110, 0.46)))


def make_smoothstep(img):
    """Smoothstep: an S curve rising from 0 to 1 on a plot board."""
    board(img)
    def f(x):
        t = min(1, max(0, (x - 70) / 116))
        return 200 - 144 * t * t * (3 - 2 * t)
    part(img, stroke(curve(f, 36, 220, 60), 24), GREEN, THIN)


def make_ping_pong(img):
    """Ping pong: two paddles with the ball going back and forth between them."""
    for cx, painter, hx in ((64, RED, 34), (192, BLUE, 222)):
        part(img, stroke([(cx, 130), (hx, 212)], 26), WOOD, THIN + 2)
        part(img, C(cx, 88, 50), painter)
    part(img, C(128, 88, 20), WHITE, THIN + 2)
    part(img, arrow([(110, 196), (160, 196)], 16, 20, 20), WHITE, THIN)
    part(img, arrow([(146, 196), (96, 196)], 16, 20, 20), WHITE, THIN)


def make_angle_to(img):
    """Angle to point: a protractor with a pointer aimed at a red target."""
    cx, cy, r = 128, 196, 114
    pro = U(I(C(cx, cy, r), R(0, 0, 256, cy)), R(cx - r, cy - 2, cx + r, cy + 26, 10))
    part(img, pro, WHITE)
    ticks = []
    for i in range(1, 12):
        a = math.radians(180 + i * 15)
        ln = 22 if i % 3 == 0 else 12
        ticks.append(stroke([(cx + (r - 6) * math.cos(a), cy + (r - 6) * math.sin(a)),
                             (cx + (r - 6 - ln) * math.cos(a), cy + (r - 6 - ln) * math.sin(a))], 6))
    paint(img, U(*ticks), ROW)
    a = math.radians(-52)
    tip = (cx + 84 * math.cos(a), cy + 84 * math.sin(a))
    part(img, arrow([(cx, cy), tip], 18, 22, 26), GOLD, THIN + 2)
    part(img, C(cx, cy, 18), BLUE, THIN)
    part(img, C(cx + 120 * math.cos(a), cy + 120 * math.sin(a), 22), RED, THIN + 2)


def make_percent(img):
    """Percent of: a pie chart with a percent tag."""
    cx, cy, r = 116, 116, 100
    paint(img, dilate(C(cx, cy, r), RIM * S), BLACK)
    WHITE(img, C(cx, cy, r))
    GREEN(img, wedge(cx, cy, r, 0, 270))
    paint(img, I(U(stroke([(cx, cy), (cx + r, cy)], 6), stroke([(cx, cy), (cx, cy - r)], 6)), C(cx, cy, r)), BLACK)
    text_glyph(img, "%", 104, (190, 192), GOLD, 8)


def make_snap(img):
    """Snap to grid: a gold block pulled into the nearest grid cell."""
    board(img, grid=3)
    cell = 228 / 3
    x, y = 14 + cell, 14 + cell
    ghost = R(x + 42, y - 40, x + cell + 42, y + cell - 40, 10)
    paint(img, I(D(dilate(ghost, 3 * S), erode(ghost, 3 * S)), R(20, 20, 236, 236, 16)), (255, 255, 255), 0.85)
    part(img, R(x + 6, y + 6, x + cell - 6, y + cell - 6, 10), GOLD)
    part(img, arrow([(204, 52), (176, 80)], 14, 18, 18), WHITE, THIN)


def make_pi(img):
    """pi: a bold gold pi sign."""
    text_glyph(img, "\u03c0", 230, (128, 112), GOLD)


# ---- color ---------------------------------------------------------------------------------

def make_rgb(img):
    """RGB color: three overlapping red, green and blue circles."""
    cs = [(128, 84, (240, 40, 50)), (86, 156, (40, 200, 60)), (170, 156, (40, 110, 255))]
    masks = [C(x, y, 66) for x, y, _ in cs]
    paint(img, dilate(U(*masks), RIM * S), BLACK)
    for m, (_, _, rgb) in zip(masks, cs):
        rgb_painter(rgb)(img, m)
    r, g, b = masks
    fill(img, I(r, g), (255, 250, 140), (250, 220, 30))
    fill(img, I(r, b), (255, 160, 250), (230, 60, 220))
    fill(img, I(g, b), (170, 255, 255), (30, 210, 230))
    fill(img, I(I(r, g), b), (255, 255, 255), (230, 236, 245))
    for m in masks:
        paint(img, D(dilate(m, 2 * S), erode(m, 2 * S)), BLACK)


def make_hsv(img):
    """HSV color: a hue wheel fading to white with a picker ring."""
    hues = [(255, 60, 70), (255, 140, 40), (255, 220, 50), (150, 225, 50), (40, 200, 90), (30, 210, 220),
            (40, 130, 255), (110, 80, 255), (190, 70, 255), (250, 70, 190)]
    swatch_wheel(img, 128, 128, 112, hues)
    for i in range(14):
        paint(img, C(128, 128, 70 - i * 5), (255, 255, 255), 0.18)
    ring = D(C(196, 84, 24), C(196, 84, 13))
    part(img, ring, WHITE, THIN)


def make_mix(img):
    """Mix colors: a red and a blue drop making a purple drop."""
    part(img, drop(60, 98, 40), RED)
    part(img, drop(196, 98, 40), BLUE)
    part(img, drop(128, 180, 54), PURPLE)
    paint(img, oval(108, 182, 10, 18, 20), (255, 255, 255), 0.7)


def make_random_color(img):
    """Random color: two dice in bright colors."""
    color_die(img, 86, 86, 68, PINK, 5)
    color_die(img, 168, 168, 70, CYAN, 4)


def make_rainbow(img):
    """Rainbow color: a rainbow arc between two clouds."""
    cx, cy = 128, 196
    bands = [(255, 60, 60), (255, 150, 40), (255, 225, 50), (90, 210, 60), (40, 150, 255), (150, 80, 240)]
    r0, bw = 110, 13
    arc = D(I(C(cx, cy, r0), R(0, 0, 256, cy)), C(cx, cy, r0 - bw * len(bands)))
    paint(img, dilate(arc, RIM * S), BLACK)
    for i, rgb in enumerate(bands):
        band = I(D(C(cx, cy, r0 - i * bw), C(cx, cy, r0 - (i + 1) * bw)), arc)
        fill(img, band, tuple(min(255, v + 50) for v in rgb), rgb)
    for x in (52, 204):
        part(img, U(C(x - 14, cy + 8, 20), C(x + 4, cy - 8, 26), C(x + 20, cy + 10, 18), R(x - 34, cy + 6, x + 36, cy + 30, 12)), WHITE)


def make_brightness(img):
    """Lighten / darken: a sun whose right half is dimmed."""
    cx, cy = 128, 128
    rays = []
    for i in range(8):
        a = i * math.pi / 4
        rays.append(axis_poly((cx, cy), (math.cos(a), math.sin(a)), [(66, -24), (114, 0), (66, 24)]))
    sun = U(*rays, C(cx, cy, 74))
    part(img, sun, GOLD)
    paint(img, dilate(C(cx, cy, 74), 6 * S), BLACK)
    fill(img, C(cx, cy, 74), (255, 250, 150), (255, 200, 20))
    dark = R(cx, 0, 256, 256)
    paint(img, I(sun, dark), (30, 20, 60), 0.55)
    paint(img, I(R(cx - 3, 0, cx + 3, 256), C(cx, cy, 74)), BLACK)


def make_channel(img):
    """Color channel: red, green and blue bars with the green one picked."""
    bars = ((22, 124, RED), (98, 70, GREEN), (174, 150, BLUE))
    for x, top, painter in bars:
        part(img, R(x, top, x + 60, 234, 12), painter)
    part(img, arrow([(128, 24), (128, 40)], 18, 24, 20), WHITE, THIN + 2)


def make_invert(img):
    """Inverted color: a yin-yang of orange and its opposite blue."""
    cx, cy, r = 128, 128, 110
    disk = C(cx, cy, r)
    left = D(U(I(disk, R(0, 0, cx, 256)), C(cx, cy - r / 2, r / 2)), C(cx, cy + r / 2, r / 2))
    right = D(disk, left)
    paint(img, dilate(disk, RIM * S), BLACK)
    ORANGE(img, left)
    BLUE(img, right)
    paint(img, I(D(dilate(left, 2 * S), erode(left, 2 * S)), disk), BLACK)
    part(img, C(cx, cy - r / 2, 16), BLUE, 4)
    part(img, C(cx, cy + r / 2, 16), ORANGE, 4)


ICONS = {
    "math.op": make_op,
    "math.unary": make_unary,
    "math.lerp": make_lerp,
    "math.clamp": make_clamp,
    "math.random": make_random,
    "math.distance": make_distance,
    "math.sin_cos": make_sin_cos,
    "math.remap": make_remap,
    "math.number": make_number,
    "math.random_int": make_random_int,
    "math.atan2": make_atan2,
    "math.round_to": make_round_to,
    "math.func": make_func,
    "math.wave": make_wave,
    "math.smoothstep": make_smoothstep,
    "math.ping_pong": make_ping_pong,
    "math.angle_to": make_angle_to,
    "math.percent": make_percent,
    "math.snap": make_snap,
    "math.pi": make_pi,
    "color.rgb": make_rgb,
    "color.hsv": make_hsv,
    "color.mix": make_mix,
    "color.random": make_random_color,
    "color.rainbow": make_rainbow,
    "color.brightness": make_brightness,
    "color.channel": make_channel,
    "color.invert": make_invert,
}
