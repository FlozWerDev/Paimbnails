"""Generates one icon per Paimon Hub function card: resources/paim_hub_*.png.

Each glyph says what its card opens, using the same flat GD look as the other paim_ui and
paim_garage glyphs (black outline, vertical ramp, bevel). Every "Configurar" card shows the
object it configures with a small gear badge, so the cards stay distinct between categories.

The cards draw these at 16 points, so the files are 128 px (32 points at UHD) instead of 256.

Run from the repo root: python tools/gen_hub_icons.py [--preview preview.png]
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, os.path.dirname(__file__))
from gen_gd_ui_icons import (  # noqa: E402
    N, OUT, S, canvas, fill, gold_part, paint, star_points,
)
from gen_gd_ui_icons import dilate as _wrapping_dilate  # noqa: E402
from gen_garage_icons import (  # noqa: E402
    BLACK, CYAN, GREEN, PURPLE, WHITE_BOTTOM, WHITE_TOP, bevel, solid, white_body,
)

OUT_PX = 128
RIM = 10          # outline of main shapes, same as the other glyphs
THIN = 6          # outline of small details

FONTS = (
    r"C:\Windows\Fonts\ariblk.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
)

GOLD = gold_part
WHITE = white_body
SILVER = solid((240, 244, 250), (150, 160, 175), (40, 50, 70))
PINK = solid((255, 150, 225), (230, 50, 170), (110, 0, 70))
RED = solid((255, 120, 100), (225, 35, 35), (110, 0, 0))
BLUE = solid((110, 170, 255), (40, 90, 235), (10, 30, 110))
ORANGE = solid((255, 200, 100), (245, 120, 30), (120, 50, 0))
BLURPLE = solid((150, 160, 255), (88, 101, 242), (30, 35, 120))
TWITCH = solid((190, 140, 255), (130, 70, 235), (50, 20, 110))
DARK = solid((92, 92, 116), (44, 44, 60), BLACK)
WOOD = solid((255, 232, 186), (226, 170, 110), (110, 70, 30))
GLOBE = solid((110, 230, 255), (20, 120, 230), (0, 50, 120))
GRAY = solid((170, 176, 190), (105, 112, 128), (40, 44, 56))

SKY_TOP, SKY_BOTTOM = (40, 255, 246), (0, 176, 255)
HILL_LIGHT, HILL_DARK = (178, 255, 72), (70, 190, 30)
ROW = (150, 165, 185)


# ---- masks, in 256-unit coordinates -------------------------------------------------------

def dilate(mask, r):
    """The shared dilate offsets with wrap-around; pad first so shapes near an edge cannot
    leak their outline onto the opposite side."""
    pad = int(r) + S
    big = Image.new("L", (N + 2 * pad, N + 2 * pad), 0)
    big.paste(mask, (pad, pad))
    return _wrapping_dilate(big, r).crop((pad, pad, pad + N, pad + N))


def erode(mask, r):
    return ImageChops.invert(dilate(ImageChops.invert(mask), r))


def blank():
    return Image.new("L", (N, N), 0)


def _draw(fn):
    m = blank()
    fn(ImageDraw.Draw(m))
    return m


def sc(points):
    return [(x * S, y * S) for x, y in points]


def C(cx, cy, r):
    return _draw(lambda d: d.ellipse(((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S), fill=255))


def E(x0, y0, x1, y1):
    return _draw(lambda d: d.ellipse((x0 * S, y0 * S, x1 * S, y1 * S), fill=255))


def R(x0, y0, x1, y1, r=0):
    return _draw(lambda d: d.rounded_rectangle((x0 * S, y0 * S, x1 * S, y1 * S), r * S, fill=255))


def P(points):
    return _draw(lambda d: d.polygon(sc(points), fill=255))


def U(*masks):
    out = masks[0]
    for m in masks[1:]:
        out = ImageChops.lighter(out, m)
    return out


def D(a, b):
    return ImageChops.subtract(a, b)


def I(a, b):
    return ImageChops.multiply(a, b)


def stroke(points, w):
    """Polyline with round joints and round caps."""
    def draw(d):
        pts = sc(points)
        d.line(pts, fill=255, width=round(w * S), joint="curve")
        r = w * S / 2
        for x, y in (pts[0], pts[-1]):
            d.ellipse((x - r, y - r, x + r, y + r), fill=255)
    return _draw(draw)


def arc_points(cx, cy, r, start, end, steps=48):
    """Screen angles in degrees: 0 points right, 90 points down; goes from start to end."""
    return [
        (cx + r * math.cos(math.radians(start + (end - start) * i / steps)),
         cy + r * math.sin(math.radians(start + (end - start) * i / steps)))
        for i in range(steps + 1)
    ]


def arrow_head(points, half, length):
    """Triangle continuing the last segment of `points`."""
    (x0, y0), (x1, y1) = points[-2], points[-1]
    dist = math.hypot(x1 - x0, y1 - y0) or 1.0
    tx, ty = (x1 - x0) / dist, (y1 - y0) / dist
    nx, ny = -ty, tx
    return P([(x1 + nx * half, y1 + ny * half), (x1 - nx * half, y1 - ny * half),
              (x1 + tx * length, y1 + ty * length)])


def arrow(points, w, half=None, length=None):
    half = half if half is not None else w * 1.15
    length = length if length is not None else w * 1.3
    body = _draw(lambda d: d.line(sc(points), fill=255, width=round(w * S), joint="curve"))
    x, y = points[0]
    body = U(body, C(x, y, w / 2))
    return U(body, arrow_head(points, half, length))


def oval(cx, cy, rx, ry, deg):
    a = math.radians(deg)
    pts = []
    for i in range(72):
        t = i * math.tau / 72
        x, y = rx * math.cos(t), ry * math.sin(t)
        pts.append((cx + x * math.cos(a) - y * math.sin(a), cy + x * math.sin(a) + y * math.cos(a)))
    return P(pts)


def axis_poly(origin, u, pts):
    """Polygon in (t, s) coordinates: t along unit vector u from origin, s across it."""
    ox, oy = origin
    ux, uy = u
    vx, vy = -uy, ux
    return P([(ox + ux * t + vx * s, oy + uy * t + vy * s) for t, s in pts])


def four_star(cx, cy, r, inner=0.32):
    pts = []
    for i in range(8):
        a = -math.pi / 2 + i * math.pi / 4
        rr = r if i % 2 == 0 else r * inner
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return P(pts)


def gear_mask(cx, cy, ro, ri, teeth=8, rot=math.pi / 8):
    p = math.tau / teeth
    pts = []
    for i in range(teeth):
        b = rot + i * p
        for f, r in ((-0.27, ri), (-0.15, ro), (0.15, ro), (0.27, ri)):
            pts.append((cx + r * math.cos(b + f * p), cy + r * math.sin(b + f * p)))
    return U(P(pts), C(cx, cy, ri))


def glyph(text, size, center):
    for path in FONTS:
        if os.path.exists(path):
            font = ImageFont.truetype(path, size * S)
            break
    else:
        raise SystemExit("no bold font found; add one to FONTS")
    return _draw(lambda d: d.text((center[0] * S, center[1] * S), text, font=font, fill=255, anchor="mm"))


# ---- drawing helpers -----------------------------------------------------------------------

def part(img, mask, painter, rim=RIM):
    paint(img, dilate(mask, rim * S), BLACK)
    painter(img, mask)


def flat(rgb):
    return lambda img, mask: paint(img, mask, rgb)


def ramp(top, bottom):
    return lambda img, mask: fill(img, mask, top, bottom)


def gear_badge(img, cx=194, cy=194, r=46):
    part(img, gear_mask(cx, cy, r, r * 0.74), SILVER)
    hole = C(cx, cy, r * 0.3)
    paint(img, dilate(hole, 5 * S), BLACK)
    fill(img, hole, (130, 140, 160), (70, 78, 95))


def scene_in(img, mask, sun=True):
    """Sky, sun and two hills clipped to `mask`, like paim_ui_showThumb."""
    x0, y0, x1, y1 = (v / S for v in mask.getbbox())
    w, h = x1 - x0, y1 - y0
    scene = canvas()
    fill(scene, mask, SKY_TOP, SKY_BOTTOM)
    if sun:
        sr = min(w, h) * 0.14
        sun_mask = C(x1 - w * 0.24, y0 + h * 0.3, sr)
        paint(scene, dilate(sun_mask, 4 * S), BLACK)
        fill(scene, sun_mask, (255, 250, 120), (255, 184, 0))
    back = E(x0 + w * 0.35, y0 + h * 0.55, x0 + w * 1.25, y0 + h * 1.5)
    front = E(x0 - w * 0.3, y0 + h * 0.42, x0 + w * 0.75, y0 + h * 1.6)
    for hill in (back, front):
        paint(scene, dilate(hill, 4 * S), BLACK)
        fill(scene, hill, HILL_LIGHT, HILL_DARK)
    scene.putalpha(ImageChops.multiply(scene.getchannel("A"), mask))
    img.alpha_composite(scene)


def person(img, cx, top, head_r, body_w, body_h, painter):
    head = C(cx, top + head_r, head_r)
    by = top + head_r * 2 + head_r * 0.22
    body = I(E(cx - body_w / 2, by, cx + body_w / 2, by + body_h * 1.7), R(cx - body_w / 2, by - 4, cx + body_w / 2, by + body_h, 20))
    part(img, body, painter)
    part(img, head, painter)


def pencil(img, tip, u, length, half):
    """Yellow pencil from `tip` along unit vector u: graphite, wood cone, body, ferrule, eraser."""
    cone = half * 2.3
    ferrule0, eraser0 = length - half * 2.0, length - half * 1.2
    wood = axis_poly(tip, u, [(0, 0), (cone, -half), (cone, half)])
    lead = axis_poly(tip, u, [(-2, 0), (cone * 0.38, -half * 0.42), (cone * 0.38, half * 0.42)])
    body = axis_poly(tip, u, [(cone - 1, -half), (ferrule0, -half), (ferrule0, half), (cone - 1, half)])
    ferrule = axis_poly(tip, u, [(ferrule0, -half), (eraser0, -half), (eraser0, half), (ferrule0, half)])
    ex, ey = tip[0] + u[0] * (length - half * 0.6), tip[1] + u[1] * (length - half * 0.6)
    eraser = U(axis_poly(tip, u, [(eraser0, -half), (length - half * 0.6, -half),
                                  (length - half * 0.6, half), (eraser0, half)]), C(ex, ey, half))
    whole = U(wood, body, ferrule, eraser)
    paint(img, dilate(whole, RIM * S), BLACK)
    fill(img, wood, (255, 228, 180), (220, 170, 110))
    paint(img, lead, (40, 40, 50))
    GOLD(img, body)
    SILVER(img, ferrule)
    PINK(img, eraser)
    for t in (cone, ferrule0, eraser0):
        line = axis_poly(tip, u, [(t - 2, -half - 2), (t + 2, -half - 2), (t + 2, half + 2), (t - 2, half + 2)])
        paint(img, I(line, dilate(whole, 1 * S)), BLACK)


def eighth_note(img, head_c, stem_x, stem_top, painter, rx=34, ry=25, flag=True):
    hx, hy = head_c
    head = oval(hx, hy, rx, ry, -22)
    stem = R(stem_x, stem_top, stem_x + 17, hy, 4)
    shape = U(head, stem)
    if flag:
        shape = U(shape, stroke([(stem_x + 9, stem_top + 6), (stem_x + 34, stem_top + 28),
                                 (stem_x + 44, stem_top + 56), (stem_x + 34, stem_top + 86)], 15))
    part(img, shape, painter)


# ---- icons ---------------------------------------------------------------------------------

def make_account(img):
    """Mi Cuenta: the player with a verified shield (session and permissions)."""
    person(img, 108, 20, 44, 172, 98, CYAN)
    shield = P([(192, 124), (238, 140), (234, 188), (192, 238), (150, 188), (146, 140)])
    part(img, shield, GREEN)
    check = stroke([(170, 180), (188, 198), (216, 160)], 14)
    paint(img, dilate(check, 5 * S), BLACK)
    fill(img, check, WHITE_TOP, WHITE_BOTTOM)


def make_modules(img):
    """Modulos: an on switch over an off switch."""
    part(img, R(18, 30, 238, 118, 44), GREEN)
    part(img, C(194, 74, 32), WHITE, THIN + 2)
    part(img, R(18, 138, 238, 226, 44), GRAY)
    part(img, C(62, 182, 32), WHITE, THIN + 2)


def make_settings(img):
    """General / Configurar: language globe plus the settings gear."""
    globe = C(106, 106, 90)
    part(img, globe, GLOBE)
    lines = U(
        stroke([(16, 106), (196, 106)], 8),
        stroke([(106, 16), (106, 196)], 8),
        stroke([(30, 62), (182, 62)], 8),
        stroke([(30, 150), (182, 150)], 8),
        D(E(58, 16, 154, 196), E(66, 24, 146, 188)),
    )
    paint(img, I(lines, erode(globe, 2 * S)), (255, 255, 255), 0.85)
    gear_badge(img)


def make_manager_cut(img):
    """Manager Cut: a keycap with a shortcut bolt and a touch tap."""
    part(img, R(14, 16, 166, 168, 30), ramp((205, 215, 225), (140, 150, 168)))
    top = R(30, 26, 150, 136, 22)
    fill(img, top, WHITE_TOP, (220, 232, 240))
    bolt = P([(100, 38), (58, 92), (86, 92), (72, 128), (122, 70), (94, 70), (110, 38)])
    paint(img, dilate(bolt, 5 * S), BLACK)
    GOLD(img, bolt)
    ring = D(C(190, 190, 46), C(190, 190, 34))
    part(img, ring, WHITE, THIN + 1)
    part(img, C(190, 190, 20), GOLD, THIN + 1)


def make_updates(img):
    """Actualizaciones: a download arrow inside a circular update arrow."""
    pts = arc_points(128, 128, 90, -60, 222)
    part(img, arrow(pts, 28, 30, 34), GREEN)
    down = U(R(110, 64, 146, 132, 6), P([(78, 124), (178, 124), (128, 182)]))
    part(img, down, WHITE, THIN + 2)


def make_community(img):
    """Comunidad: a group of three players."""
    person(img, 62, 54, 30, 100, 76, PINK)
    person(img, 194, 54, 30, 100, 76, CYAN)
    person(img, 128, 40, 40, 146, 92, GOLD)


def make_top_news(img):
    """Top Noticias: a newspaper with a crown."""
    part(img, R(18, 56, 198, 238, 14), WHITE)
    photo = R(38, 78, 112, 136, 6)
    paint(img, dilate(photo, 4 * S), BLACK)
    fill(img, photo, (120, 220, 255), (40, 140, 230))
    for box in ((124, 82, 178, 94), (124, 104, 178, 116), (124, 124, 166, 136),
                (38, 154, 178, 168), (38, 182, 178, 196), (38, 208, 134, 222)):
        paint(img, R(*box, 6), ROW)
    crown = P([(140, 102), (140, 46), (164, 68), (189, 28), (214, 68), (238, 46), (238, 102)])
    part(img, crown, GOLD)
    for x in (163, 189, 215):
        gem = C(x, 88, 7)
        paint(img, dilate(gem, 3 * S), BLACK)
        paint(img, gem, (255, 70, 120))


def make_paimon_base(img):
    """Paimon Base: a settings cloud with a suggestion bulb."""
    cloud = U(C(78, 128, 46), C(136, 100, 60), C(192, 132, 44), R(34, 120, 234, 186, 32))
    part(img, cloud, solid((255, 255, 255), (190, 225, 245), (60, 110, 150)))
    glass = U(C(186, 168, 34), P([(166, 186), (206, 186), (200, 210), (172, 210)]))
    part(img, glass, GOLD)
    part(img, R(170, 208, 202, 236, 7), SILVER, THIN + 2)
    paint(img, stroke([(186, 182), (186, 196)], 6), (176, 84, 0), 0.8)


def make_shop(img):
    """Paimon Shop: a shopping bag with a star."""
    part(img, stroke(arc_points(128, 96, 46, 180, 360), 18), SILVER)
    part(img, P([(38, 94), (218, 94), (236, 236), (20, 236)]), PINK)
    star = P(star_points(128, 166, 44, 20))
    part(img, star, GOLD, THIN + 1)


def sword(img, origin, u, grip_painter):
    blade = axis_poly(origin, u, [(58, -13), (232, -13), (262, 0), (232, 13), (58, 13)])
    guard = axis_poly(origin, u, [(44, -34), (60, -34), (60, 34), (44, 34)])
    grip = axis_poly(origin, u, [(12, -10), (46, -10), (46, 10), (12, 10)])
    pommel = C(origin[0] + u[0] * 10, origin[1] + u[1] * 10, 15)
    whole = U(blade, guard, grip, pommel)
    paint(img, dilate(whole, RIM * S), BLACK)
    SILVER(img, blade)
    grip_painter(img, grip)
    GOLD(img, guard)
    GOLD(img, pommel)
    edge = axis_poly(origin, u, [(62, -1.5), (236, -1.5), (236, 1.5), (62, 1.5)])
    paint(img, edge, (90, 100, 120), 0.6)


def make_live_requests(img):
    """Peticiones en directo: a stream screen with the live dot."""
    part(img, R(14, 36, 242, 204, 26), TWITCH)
    screen = R(34, 56, 222, 184, 12)
    fill(img, screen, (60, 30, 100), (30, 14, 56))
    play = P([(104, 82), (104, 158), (166, 120)])
    part(img, play, WHITE, THIN + 1)
    part(img, R(70, 206, 186, 226, 8), TWITCH, THIN + 2)
    part(img, C(212, 48, 24), RED, THIN + 2)


def make_pai_draw(img):
    """PaiDraw: a pencil drawing a colored stroke."""
    wave = [(24 + i * 4, 212 - 18 * math.sin(i * 0.3)) for i in range(23)]
    line = stroke(wave, 16)
    paint(img, dilate(line, THIN * S), BLACK)
    fill(img, line, (120, 240, 255), (0, 165, 235))
    k = 1 / math.sqrt(2)
    pencil(img, wave[-1], (k, -k), 150, 23)


def make_support(img):
    """Soporte: a life buoy."""
    ring = D(C(128, 128, 110), C(128, 128, 52))
    paint(img, dilate(ring, RIM * S), BLACK)
    WHITE(img, ring)
    for start in (-70, 20, 110, 200):
        wedge = _draw(lambda d, a=start: d.pieslice((0, 0, N, N), a, a + 40, fill=255))
        band = I(ring, wedge)
        RED(img, band)
    paint(img, D(C(128, 128, 60), C(128, 128, 52)), BLACK)


def make_reset(img):
    """Reiniciar ajustes: a red counter-clockwise arrow around a gear."""
    pts = arc_points(128, 128, 88, -60, 226)
    shape = arrow(pts, 30, 32, 36).transpose(Image.FLIP_LEFT_RIGHT)
    part(img, shape, RED)
    part(img, gear_mask(128, 128, 44, 32), SILVER)
    hole = C(128, 128, 13)
    paint(img, dilate(hole, 5 * S), BLACK)
    fill(img, hole, (130, 140, 160), (70, 78, 95))


def make_thumb_settings(img):
    """Miniaturas / Configurar: thumbnail cells and the gear."""
    for y in (18, 112):
        part(img, R(14, y, 206, y + 78, 16), WHITE)
        pic = R(26, y + 12, 86, y + 66, 8)
        paint(img, dilate(pic, 4 * S), BLACK)
        scene_in(img, pic, sun=False)
        paint(img, R(100, y + 20, 192, y + 34, 7), ROW)
        paint(img, R(100, y + 44, 166, y + 58, 7), ROW)
    gear_badge(img, 196, 196, 44)


def make_thumb_effects(img):
    """Miniaturas / Efectos: a magic wand with sparkles."""
    k = 1 / math.sqrt(2)
    stick = axis_poly((34, 222), (k, -k), [(0, -13), (150, -13), (150, 13), (0, 13)])
    tip = axis_poly((34, 222), (k, -k), [(108, -13), (150, -13), (150, 13), (108, 13)])
    paint(img, dilate(U(stick, C(34 + 3, 222 - 3, 13)), RIM * S), BLACK)
    DARK(img, U(stick, C(37, 219, 13)))
    WHITE(img, tip)
    part(img, P(star_points(172, 84, 64, 28)), GOLD)
    part(img, four_star(62, 64, 30), solid((120, 240, 255), (0, 165, 235), (0, 70, 130)), THIN + 1)
    part(img, four_star(210, 186, 28), PINK, THIN + 1)


def make_thumb_requests(img):
    """Miniaturas / Peticiones: a Discord-colored request bubble holding a thumbnail."""
    bubble = U(R(16, 20, 240, 184, 40), P([(58, 166), (46, 234), (120, 178)]))
    part(img, bubble, BLURPLE)
    pic = R(58, 50, 198, 154, 10)
    paint(img, dilate(pic, 7 * S), BLACK)
    scene_in(img, pic)


def make_level_settings(img):
    """Nivel / Configurar: a GD level scene and the gear."""
    frame = R(14, 14, 208, 208, 24)
    paint(img, dilate(frame, RIM * S), BLACK)
    fill(img, frame, (70, 150, 255), (30, 70, 200))
    ground = I(frame, R(0, 148, 256, 256))
    fill(img, ground, (24, 56, 160), (10, 30, 110))
    paint(img, I(frame, R(0, 146, 256, 152)), (255, 255, 255), 0.9)
    cube_body = R(36, 92, 90, 146, 6)
    part(img, cube_body, ORANGE, THIN + 1)
    face = R(51, 107, 75, 131, 3)
    paint(img, dilate(face, 4 * S), BLACK)
    fill(img, face, (120, 240, 255), (0, 165, 235))
    spike = P([(112, 146), (142, 88), (172, 146)])
    paint(img, dilate(spike, 5 * S), (255, 255, 255))
    fill(img, spike, (70, 70, 80), (0, 0, 0))
    gear_badge(img)


def make_progress_bar(img):
    """Nivel / Barra Progreso: a half full bar with a position marker."""
    part(img, R(14, 98, 242, 178, 40), DARK)
    bar = R(26, 110, 162, 166, 28)
    GREEN(img, bar)
    paint(img, R(44, 118, 150, 128, 5), (255, 255, 255), 0.5)
    marker = P([(132, 30), (190, 30), (161, 80)])
    part(img, marker, GOLD, THIN + 2)


def make_audio_settings(img):
    """Audio / Configurar: beamed notes and the gear."""
    notes = U(
        oval(48, 176, 32, 24, -22), R(64, 52, 81, 176, 4),
        oval(146, 150, 32, 24, -22), R(162, 26, 179, 150, 4),
        P([(64, 52), (179, 26), (179, 62), (64, 88)]),
    )
    part(img, notes, GOLD)
    gear_badge(img, 196, 198, 44)


def make_profile_music(img):
    """Audio / Musica Perfil: the player and their song."""
    person(img, 90, 30, 40, 150, 92, CYAN)
    eighth_note(img, (176, 200), 192, 74, PINK, rx=30, ry=23)


def make_dynamic_volume(img):
    """Audio / Volumen Dinamico: a speaker with sound waves."""
    speaker = U(R(16, 90, 72, 166, 10), P([(58, 92), (124, 38), (124, 218), (58, 164)]))
    part(img, speaker, WHITE)
    for r, painter in ((52, CYAN), (92, GOLD)):
        wave = stroke(arc_points(124, 128, r, -48, 48, 24), 18)
        part(img, wave, painter, THIN + 1)


def make_dynamic_song(img):
    """Audio / Cancion Dinamica: the level song diving under water."""
    eighth_note(img, (98, 150), 116, 22, PURPLE, rx=38, ry=28)
    for i, (x, y, r) in enumerate(((190, 104, 13), (216, 64, 9), (178, 56, 7))):
        part(img, C(x, y, r), WHITE, 5)
    for y in (180, 214):
        wave = stroke([(20 + i * 6, y + 9 * math.sin(i * 0.52)) for i in range(37)], 16)
        part(img, wave, solid((120, 240, 255), (0, 140, 230), (0, 60, 130)), THIN + 1)


def make_bg_editor(img):
    """Fondos / Editor Fondos: a background picture being edited."""
    pic = R(14, 22, 214, 196, 18)
    paint(img, dilate(pic, RIM * S), BLACK)
    scene_in(img, pic)
    k = 1 / math.sqrt(2)
    pencil(img, (128, 214), (k, -k), 160, 21)


def make_liquid_glass(img):
    """Fondos / Liquid Glass: a frosted pane over colored shapes."""
    shapes = canvas()
    part(shapes, C(92, 98, 52), PINK)
    part(shapes, R(118, 118, 214, 214, 20), solid((120, 240, 255), (0, 165, 235), (0, 70, 130)))
    pane = R(34, 34, 222, 222, 42)
    sharp = shapes.copy()
    sharp.putalpha(ImageChops.multiply(sharp.getchannel("A"), D(blank().point(lambda _: 255), pane)))
    frosted = shapes.filter(ImageFilter.GaussianBlur(9 * S))
    frosted.putalpha(ImageChops.multiply(frosted.getchannel("A"), pane))
    img.alpha_composite(sharp)
    img.alpha_composite(frosted)
    paint(img, pane, (215, 245, 255), 0.42)
    streaks = U(P([(70, 34), (118, 34), (34, 118), (34, 70)]), P([(140, 34), (160, 34), (34, 160), (34, 140)]))
    paint(img, I(streaks, pane), (255, 255, 255), 0.7)
    paint(img, D(pane, ImageChops.offset(pane, 6 * S, 6 * S)), (255, 255, 255), 0.9)
    paint(img, D(dilate(pane, RIM * S), pane), BLACK)


def make_dynamic_ambient(img):
    """Fondos / Dynamic Ambient: a bulb shining colors taken from the background."""
    cx, cy = 128, 112
    colors = ((255, 70, 205), (40, 215, 255), (255, 222, 50), (90, 220, 80), (255, 140, 40))
    for angle, rgb in zip((180, 225, 270, 315, 0), colors):
        a = math.radians(angle)
        ray = stroke([(cx + 80 * math.cos(a), cy + 80 * math.sin(a)),
                      (cx + 104 * math.cos(a), cy + 104 * math.sin(a))], 18)
        shade = tuple(max(0, v - 110) for v in rgb)
        part(img, ray, solid(tuple(min(255, v + 50) for v in rgb), rgb, shade), THIN + 1)
    glass = U(C(cx, cy, 60), P([(98, 150), (158, 150), (150, 184), (106, 184)]))
    part(img, glass, solid((255, 255, 190), (255, 205, 40), (176, 84, 0)))
    base = R(104, 180, 152, 222, 9)
    part(img, base, SILVER, THIN + 2)
    paint(img, stroke([(110, 196), (146, 196)], 5), (60, 70, 90), 0.8)
    paint(img, stroke([(110, 208), (146, 208)], 5), (60, 70, 90), 0.8)


def make_bg_transitions(img):
    """Fondos / Transiciones: one scene sliding into the next."""
    part(img, R(14, 14, 148, 148, 18), solid((120, 130, 255), (50, 60, 190), (10, 10, 80)))
    part(img, C(60, 58, 20), WHITE, THIN)
    part(img, R(108, 108, 242, 242, 18), ORANGE)
    part(img, C(196, 196, 22), GOLD, THIN)
    pts = arc_points(108, 148, 88, -78, -6, 24)
    part(img, arrow(pts, 22, 24, 28), WHITE, THIN + 2)


def make_guide(img):
    """Extras / Guia de Paimon: a help bubble."""
    bubble = U(R(18, 18, 238, 188, 50), P([(146, 170), (194, 236), (96, 180)]))
    part(img, bubble, WHITE)
    mark = glyph("?", 150, (128, 106))
    paint(img, dilate(mark, 7 * S), BLACK)
    GOLD(img, mark)


def make_quick_hub(img):
    """Extras / Quick Hub: a radial menu."""
    ring = D(C(128, 128, 112), C(128, 128, 46))
    gaps = U(stroke([(0, 0), (256, 256)], 26), stroke([(256, 0), (0, 256)], 26))
    wedges = D(ring, gaps)
    for start, painter in ((225, GREEN), (315, solid((120, 240, 255), (0, 165, 235), (0, 70, 130))),
                           (45, PINK), (135, GOLD)):
        quad = _draw(lambda d, a=start: d.pieslice((0, 0, N, N), a, a + 90, fill=255))
        part(img, I(wedges, quad), painter, 8)
    part(img, C(128, 128, 28), WHITE, 8)


def make_smooth_ui(img):
    """Extras / Smooth UI: an easing curve with the moving ball."""
    pts = []
    p0, p1, p2, p3 = (30, 220), (160, 220), (96, 44), (214, 44)
    for i in range(41):
        t = i / 40
        mt = 1 - t
        pts.append((mt ** 3 * p0[0] + 3 * mt * mt * t * p1[0] + 3 * mt * t * t * p2[0] + t ** 3 * p3[0],
                    mt ** 3 * p0[1] + 3 * mt * mt * t * p1[1] + 3 * mt * t * t * p2[1] + t ** 3 * p3[1]))
    part(img, stroke(pts, 22), WHITE)
    part(img, C(30, 220, 18), solid((120, 240, 255), (0, 165, 235), (0, 70, 130)), THIN + 2)
    part(img, C(206, 48, 32), GOLD)


def make_dynamic_transition(img):
    """Extras / Dynamic Transition: a layer growing out of its button."""
    window = R(80, 18, 242, 176, 18)
    part(img, window, WHITE)
    bar = I(window, R(0, 0, 256, 58))
    fill(img, bar, (120, 240, 255), (0, 165, 235))
    paint(img, I(window, R(0, 56, 256, 62)), BLACK)
    for box in ((98, 80, 220, 94), (98, 106, 200, 120), (98, 132, 210, 146)):
        paint(img, R(*box, 7), ROW)
    part(img, R(14, 168, 104, 236, 18), GOLD)
    part(img, arrow([(74, 182), (128, 128)], 20, 24, 26), WHITE, THIN + 2)


def make_pet(img):
    """Extras / Mascota: a paw print."""
    for toe in (oval(52, 102, 26, 34, -24), oval(102, 60, 28, 36, -8),
                oval(158, 60, 28, 36, 8), oval(206, 102, 26, 34, 24)):
        part(img, toe, ORANGE)
    pad = U(E(62, 124, 194, 230), E(50, 150, 120, 222), E(136, 150, 206, 222))
    part(img, pad, ORANGE)


def make_cursor(img):
    """Extras / Cursor: a custom pointer with a sparkle."""
    pointer = P([(52, 18), (52, 210), (98, 168), (130, 236), (166, 220), (136, 154), (198, 154)])
    part(img, pointer, WHITE)
    part(img, four_star(196, 62, 42), GOLD, THIN + 2)


def make_hover(img):
    """Extras / Hover: a button reacting to the pointer."""
    part(img, R(14, 30, 222, 146, 32), GREEN)
    for r in (32, 54):
        wave = stroke(arc_points(144, 108, r, 190, 260, 16), 11)
        part(img, wave, WHITE, THIN)
    pointer = P([(144, 108), (144, 236), (174, 208), (196, 248), (218, 238), (198, 198), (240, 198)])
    part(img, pointer, WHITE)


def make_slider(img):
    """Extras / Slider: a list with a custom scroll bar."""
    part(img, R(14, 18, 176, 238, 18), WHITE)
    for y in (44, 86, 128, 170):
        paint(img, R(34, y, 156, y + 20, 10), ROW)
    part(img, R(194, 18, 242, 238, 24), DARK)
    part(img, R(201, 56, 235, 136, 17), GOLD, THIN + 1)


def make_scroll(img):
    """Extras / Scroll: a mouse wheel with scroll arrows."""
    mouse = R(26, 34, 170, 236, 72)
    part(img, mouse, WHITE)
    paint(img, stroke([(98, 36), (98, 108)], 6), (90, 110, 130))
    paint(img, stroke([(30, 112), (166, 112)], 6), (90, 110, 130))
    part(img, R(84, 60, 112, 104, 14), GOLD, THIN)
    blue = solid((120, 240, 255), (0, 165, 235), (0, 70, 130))
    part(img, P([(196, 96), (242, 96), (219, 48)]), blue, THIN + 2)
    part(img, P([(196, 156), (242, 156), (219, 204)]), blue, THIN + 2)


def make_beat_shaders(img):
    """Extras / Beat Shaders: equalizer bars dancing to the beat."""
    colors = ((255, 70, 90), (255, 170, 40), (120, 220, 60), (40, 200, 255), (170, 90, 255))
    heights = (110, 182, 88, 150, 206)
    for i, (rgb, h) in enumerate(zip(colors, heights)):
        x = 18 + i * 46
        top = tuple(min(255, v + 70) for v in rgb)
        shade = tuple(max(0, v - 130) for v in rgb)
        part(img, R(x, 236 - h, x + 36, 236, 10), solid(top, rgb, shade), 8)


def make_rtx(img):
    """Extras / Paimon RTX: light bouncing off a glossy ball."""
    cx, cy, r = 150, 166, 70
    hit = (cx - r * 0.72, cy - r * 0.72)
    beam = U(stroke([(48, 48), hit], 16), stroke([hit, (222, 44)], 16))
    part(img, beam, solid((255, 255, 190), (255, 205, 40), (176, 84, 0)), THIN + 1)
    ball = C(cx, cy, r)
    part(img, ball, RED)
    paint(img, D(ball, ImageChops.offset(ball, -16 * S, -16 * S)), (90, 0, 10), 0.35)
    paint(img, oval(cx - 30, cy - 30, 22, 13, -40), (255, 255, 255), 0.85)
    part(img, four_star(48, 48, 38, 0.36), GOLD, THIN + 2)
    part(img, four_star(222, 44, 22, 0.36), WHITE, THIN)


def make_profile(img):
    """Extras / Perfil: a profile photo frame being edited."""
    frame = C(114, 114, 100)
    part(img, frame, GOLD)
    inner = C(114, 114, 78)
    paint(img, dilate(inner, 5 * S), BLACK)
    fill(img, inner, (120, 240, 255), (0, 165, 235))
    who = canvas()
    person(who, 114, 58, 30, 126, 90, WHITE)
    who.putalpha(ImageChops.multiply(who.getchannel("A"), inner))
    img.alpha_composite(who)
    k = 1 / math.sqrt(2)
    pencil(img, (162, 224), (k, -k), 106, 17)


def make_discord_settings(img):
    """Discord / Configurar: a presence bubble and the gear."""
    bubble = U(R(14, 26, 206, 172, 48), P([(48, 154), (38, 220), (104, 162)]))
    part(img, bubble, BLURPLE)
    for x in (62, 122):
        eye = E(x, 74, x + 36, 122)
        paint(img, eye, (255, 255, 255))
    gear_badge(img, 196, 194, 44)


def make_discord_refresh(img):
    """Discord / Refrescar: two refresh arrows around the online dot."""
    top = arc_points(128, 128, 86, 196, 318, 32)
    first = arrow(top, 26, 28, 30)
    both = U(first, first.rotate(180))
    part(img, both, BLURPLE)
    part(img, C(128, 128, 36), GREEN)


def make_my_icons(img):
    """Crear / Mis iconos: a cube and a gold plus."""
    body = R(18, 18, 178, 178, 18)
    part(img, body, GREEN)
    face = R(62, 62, 134, 134, 6)
    paint(img, dilate(face, THIN * S), BLACK)
    fill(img, face, WHITE_TOP, WHITE_BOTTOM)
    plus = U(R(178, 144, 212, 244, 9), R(145, 177, 245, 211, 9))
    part(img, plus, GOLD)


def make_texture_studio(img):
    """Crear / Texture Studio: a paint palette."""
    palette = D(U(E(14, 32, 242, 224), C(76, 196, 40)), C(166, 168, 22))
    part(img, palette, WOOD)
    blobs = (((70, 96), RED), ((118, 66), GOLD), ((174, 74), GREEN),
             ((206, 124), solid((120, 240, 255), (0, 165, 235), (0, 70, 130))), ((72, 150), PURPLE))
    for (x, y), painter in blobs:
        part(img, C(x, y, 22), painter, THIN)


def make_gif_sheet(img):
    """Crear / GIF a Sheet: film frames packed into a 2x2 sheet."""
    film = R(14, 28, 242, 228, 16)
    part(img, film, DARK)
    for i in range(6):
        x = 30 + i * 35
        for y in (38, 198):
            paint(img, R(x, y, x + 20, y + 18, 5), (220, 226, 236))
    tiles = (((34, 68, 122, 124), solid((120, 240, 255), (0, 165, 235), (0, 70, 130))),
             ((134, 68, 222, 124), PINK),
             ((34, 134, 122, 190), GOLD),
             ((134, 134, 222, 190), GREEN))
    for box, painter in tiles:
        part(img, R(*box, 8), painter, 5)


ICONS = {
    "account": make_account,
    "modules": make_modules,
    "settings": make_settings,
    "managerCut": make_manager_cut,
    "updates": make_updates,
    "community": make_community,
    "topNews": make_top_news,
    "paimonBase": make_paimon_base,
    "shop": make_shop,
    "liveRequests": make_live_requests,
    "paiDraw": make_pai_draw,
    "support": make_support,
    "reset": make_reset,
    "thumbSettings": make_thumb_settings,
    "thumbEffects": make_thumb_effects,
    "thumbRequests": make_thumb_requests,
    "levelSettings": make_level_settings,
    "progressBar": make_progress_bar,
    "audioSettings": make_audio_settings,
    "profileMusic": make_profile_music,
    "dynamicVolume": make_dynamic_volume,
    "dynamicSong": make_dynamic_song,
    "bgEditor": make_bg_editor,
    "liquidGlass": make_liquid_glass,
    "dynamicAmbient": make_dynamic_ambient,
    "bgTransitions": make_bg_transitions,
    "guide": make_guide,
    "quickHub": make_quick_hub,
    "smoothUI": make_smooth_ui,
    "dynamicTransition": make_dynamic_transition,
    "pet": make_pet,
    "cursor": make_cursor,
    "hover": make_hover,
    "slider": make_slider,
    "scroll": make_scroll,
    "beatShaders": make_beat_shaders,
    "rtx": make_rtx,
    "profile": make_profile,
    "discordSettings": make_discord_settings,
    "discordRefresh": make_discord_refresh,
    "myIcons": make_my_icons,
    "textureStudio": make_texture_studio,
    "gifSheet": make_gif_sheet,
}


def render(fn):
    img = canvas()
    fn(img)
    return img.resize((OUT_PX, OUT_PX), Image.LANCZOS)


def preview(images, path):
    """Contact sheet on the hub card color: full size row and roughly in-game size row."""
    cols = 11
    cell = 140
    rows = (len(images) + cols - 1) // cols
    sheet = Image.new("RGBA", (cols * cell, rows * cell), (84, 52, 30, 255))
    for i, (name, im) in enumerate(images):
        x, y = (i % cols) * cell, (i // cols) * cell
        sheet.alpha_composite(im.resize((96, 96), Image.LANCZOS), (x + 4, y + 4))
        sheet.alpha_composite(im.resize((32, 32), Image.LANCZOS), (x + 104, y + 4))
        ImageDraw.Draw(sheet).text((x + 4, y + 110), name, fill=(255, 255, 255, 255))
    sheet.save(path)
    print("wrote", path)


if __name__ == "__main__":
    args = sys.argv[1:]
    preview_path = None
    if "--preview" in args:
        i = args.index("--preview")
        preview_path = args[i + 1]
        del args[i:i + 2]
    only = args
    rendered = []
    for name, fn in ICONS.items():
        if only and name not in only:
            continue
        im = render(fn)
        rendered.append((name, im))
        path = os.path.join(OUT, f"paim_hub_{name}.png")
        im.save(path, optimize=True)
        print("wrote", os.path.normpath(path))
    if preview_path:
        preview(rendered, preview_path)
