"""Sensor block icons (Reporters read a value, Booleans test something). See common.py.

Conventions inside this module:
    X axis = red horizontal double arrow, Y axis = green vertical double arrow.
    A gold digit in the bottom-right corner = "how many" (a counter).
    Boolean blocks carry badge_question (badge_check for "exists").
"""
from common import *  # noqa: F401,F403


# ---- local helpers -------------------------------------------------------------------------

def _map(cx, cy, s, ox=128, oy=128):
    """Point mapper: drawing coordinates around (ox, oy) scaled by s and moved to (cx, cy)."""
    return lambda x, y: (cx + (x - ox) * s, cy + (y - oy) * s)


def dbl_arrow(img, a, b, w=26, painter=RED, rim=THIN + 2):
    """Double headed arrow whose heads end exactly at a and b."""
    ln = w * 1.25
    ax, ay = a
    bx, by = b
    dist = math.hypot(bx - ax, by - ay)
    ux, uy = (bx - ax) / dist, (by - ay) / dist
    a2 = (ax + ux * ln, ay + uy * ln)
    b2 = (bx - ux * ln, by - uy * ln)
    mid = ((ax + bx) / 2, (ay + by) / 2)
    m = U(arrow([mid, b2], w, w * 1.15, ln), arrow([mid, a2], w, w * 1.15, ln))
    part(img, m, painter, rim)


def x_arrow(img, x0, x1, y, w=26):
    dbl_arrow(img, (x0, y), (x1, y), w, RED)


def y_arrow(img, x, y0, y1, w=26):
    dbl_arrow(img, (x, y0), (x, y1), w, GREEN)


def count(img, text="3", center=(198, 194), size=118):
    """Gold counter digit in the badge corner."""
    text_glyph(img, text, size, center, GOLD)


def asset_pic(img, box, rim=RIM):
    """A mod asset: a white framed picture."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, 14), WHITE, rim)
    pic = R(x0 + 14, y0 + 14, x1 - 14, y1 - 14, 6)
    paint(img, dilate(pic, 4 * S), BLACK)
    scene_in(img, pic)


def pointer(img, x, y, s=1.0, painter=WHITE):
    """Mouse pointer with its tip at (x, y)."""
    base = [(52, 18), (52, 210), (98, 168), (130, 236), (166, 220), (136, 154), (198, 154)]
    part(img, P([(x + (px - 52) * s, y + (py - 18) * s) for px, py in base]), painter)


def rcube(img, cx, cy, half, deg, painter=ORANGE):
    """GD cube rotated by deg degrees."""
    a = math.radians(deg)
    u = (math.cos(a), math.sin(a))
    h = half
    part(img, axis_poly((cx, cy), u, [(-h, -h), (h, -h), (h, h), (-h, h)]), painter, THIN + 2)
    f = h * 0.4
    face = axis_poly((cx, cy), u, [(-f, -f), (f, -f), (f, f), (-f, f)])
    paint(img, dilate(face, 4 * S), BLACK)
    fill(img, face, *SKY)


def stopwatch(img, cx, cy, r, deg=50):
    """Stopwatch: silver case with crown button, white face, one hand."""
    part(img, R(cx - 18, cy - r - 34, cx + 18, cy - r + 8, 6), SILVER, THIN + 2)
    side = axis_poly((cx, cy), (math.cos(math.radians(-45)), math.sin(math.radians(-45))),
                     [(r - 6, -12), (r + 22, -12), (r + 22, 12), (r - 6, 12)])
    part(img, side, SILVER, THIN + 2)
    part(img, C(cx, cy, r), SILVER)
    face = C(cx, cy, r * 0.8)
    paint(img, dilate(face, 4 * S), BLACK)
    fill(img, face, WHITE_TOP, WHITE_BOTTOM)
    a = math.radians(deg - 90)
    paint(img, stroke([(cx, cy), (cx + r * 0.62 * math.cos(a), cy + r * 0.62 * math.sin(a))], max(9, r * 0.16)), INK)
    paint(img, C(cx, cy, max(7, r * 0.14)), (225, 35, 35))


def skull(img, cx, cy, s):
    m = _map(cx, cy, s)
    shape = U(C(*m(128, 106), 92 * s), R(*m(74, 140), *m(182, 226), 22 * s))
    part(img, shape, WHITE)
    for x0 in (68, 136):
        paint(img, E(*m(x0, 88), *m(x0 + 52, 142)), (40, 40, 50))
    paint(img, P([m(128, 148), m(114, 172), m(142, 172)]), (40, 40, 50))
    for x in (104, 128, 152):
        paint(img, R(*m(x - 4, 190), *m(x + 4, 226), 3 * s), (40, 40, 50))


def trophy(img, cx, cy, s):
    m = _map(cx, cy, s)
    for hx in (56, 200):
        part(img, D(C(*m(hx, 74), 38 * s), C(*m(hx, 74), 20 * s)), GOLD, THIN + 2)
    bowl = U(I(E(*m(48, -70), *m(208, 166)), R(*m(48, 24), *m(208, 166))), R(*m(48, 18), *m(208, 40), 6 * s))
    stem = R(*m(110, 150), *m(146, 196))
    base = R(*m(66, 190), *m(190, 236), 10 * s)
    part(img, U(bowl, stem, base), GOLD)
    star = P(star_points(*m(128, 82), 40 * s, 17 * s))
    paint(img, dilate(star, 5 * S), BLACK)
    fill(img, star, WHITE_TOP, WHITE_BOTTOM)


def puzzle(img, cx, cy, s, painter=GREEN):
    """A mod: puzzle piece (same as event.mod_loaded), centered on (cx, cy)."""
    m = _map(cx, cy, s, 122, 136)
    piece = D(U(R(*m(26, 78), *m(182, 234), 18 * s), C(*m(104, 70), 34 * s), C(*m(184, 156), 34 * s)),
              C(*m(26, 156), 28 * s))
    part(img, piece, painter)
    return piece


def level_card(img, text):
    """White level info card with a gold star and a short label."""
    part(img, R(14, 30, 242, 210, 22), WHITE)
    part(img, P(star_points(58, 74, 34, 15)), GOLD, THIN)
    ink_glyph(img, text, 104, (140, 140))


def bolt(img, cx, cy, s):
    """Yellow lightning bolt (an event)."""
    m = _map(cx, cy, s)
    part(img, P([m(150, 20), m(70, 140), m(122, 140), m(98, 236), m(190, 106), m(136, 106), m(170, 20)]), YELLOW)


def ground(img, y=176):
    """GD ground: blue band with a white top line."""
    part(img, R(14, y, 242, 240, 8), BLUE)
    paint(img, R(14, y, 242, y + 6), (255, 255, 255), 0.9)


def shield_mask(cx=118, cy=124, s=1.0):
    m = _map(cx, cy, s)
    return P([m(128, 14), m(228, 46), m(222, 136), m(190, 196), m(128, 242), m(66, 196), m(34, 136), m(28, 46)])


# ---- progress / attempts -------------------------------------------------------------------

def make_percent(img):
    """Current percent: the level progress bar over a percent sign."""
    part(img, R(14, 26, 242, 94, 34), DARK)
    GREEN(img, R(26, 38, 156, 82, 22))
    paint(img, R(40, 44, 142, 54, 5), (255, 255, 255), 0.5)
    text_glyph(img, "%", 136, (128, 172), WHITE)


def make_best_percent(img):
    """Best percent: a progress bar with a gold record star at its mark."""
    part(img, R(16, 150, 240, 218, 34), DARK)
    GREEN(img, R(28, 162, 184, 206, 22))
    paint(img, R(40, 168, 170, 178, 5), (255, 255, 255), 0.5)
    part(img, R(176, 100, 192, 156, 6), GOLD, THIN)
    part(img, P(star_points(184, 80, 58, 25)), GOLD)
    text_glyph(img, "%", 96, (70, 82), WHITE)


def make_is_new_best(img):
    """Is beating record?: a trophy with a question badge."""
    trophy(img, 116, 116, 0.9)
    badge_question(img)


def make_attempts(img):
    """Current attempt: the restart arrow around the attempt number."""
    part(img, arrow(arc_points(128, 128, 94, -60, 222), 28, 30, 34), GREEN)
    text_glyph(img, "7", 120, (128, 132), WHITE)


def make_deaths_session(img):
    """Session deaths: a skull with a death counter."""
    skull(img, 110, 108, 0.82)
    count(img, "3")


def make_is_practice(img):
    """Is in practice?: the green practice checkpoint diamond with a question badge."""
    gem = P([(118, 14), (218, 118), (118, 222), (18, 118)])
    part(img, gem, GREEN)
    inner = P([(118, 64), (172, 118), (118, 172), (64, 118)])
    paint(img, dilate(inner, 5 * S), BLACK)
    fill(img, inner, (230, 255, 180), (120, 220, 60))
    badge_question(img)


def make_time_in_attempt(img):
    """Attempt seconds: a stopwatch next to the player cube."""
    stopwatch(img, 150, 128, 76)
    cube(img, 18, 158, 96, 236)


def make_jumps_attempt(img):
    """Attempt jumps: the cube over its jump arc, with a jump counter."""
    part(img, arrow(arc_points(112, 200, 90, 196, 330, 32), 20, 24, 26), CYAN, THIN + 1)
    cube(img, 72, 24, 148, 100)
    part(img, R(14, 206, 150, 236, 10), WHITE, THIN + 2)
    count(img, "3")


# ---- gamemode / player state ---------------------------------------------------------------

def make_gamemode(img):
    """Current gamemode: the cube passing through a gamemode portal."""
    ring = D(E(120, 20, 216, 236), E(150, 50, 188, 206))
    part(img, ring, PINK)
    shine = D(E(128, 30, 208, 226), E(133, 35, 203, 221))
    paint(img, I(shine, ring), (255, 255, 255), 0.5)
    for y in (100, 156):
        part(img, R(14, y - 7, 56, y + 7, 7), WHITE, THIN)
    cube(img, 66, 84, 154, 172, ORANGE, RIM)


def make_is_mini(img):
    """Is mini mode?: a small cube with shrink arrows pointing at it."""
    cube(img, 92, 92, 164, 164, ORANGE, THIN + 4)
    for sx, sy in ((-1, -1), (1, -1), (-1, 1)):
        a = (128 + sx * 98, 128 + sy * 98)
        b = (128 + sx * 66, 128 + sy * 66)
        part(img, arrow([a, b], 24, 28, 26), WHITE, THIN + 2)
    badge_question(img)


def make_is_dual(img):
    """Is dual mode?: two mirrored cubes split by the dual line."""
    paint(img, R(14, 122, 242, 134, 6), BLACK)
    paint(img, R(18, 125, 238, 131, 3), (255, 255, 255))
    cube(img, 58, 20, 150, 112, ORANGE, RIM)
    cube(img, 58, 144, 150, 236, CYAN, RIM)
    badge_question(img)


def make_is_upside_down(img):
    """Is upside down?: the cube stuck to the ceiling under a gravity arrow."""
    part(img, R(14, 16, 242, 64, 8), BLUE)
    paint(img, R(14, 58, 242, 64), (255, 255, 255), 0.9)
    rcube(img, 92, 116, 46, 180)
    part(img, arrow([(196, 150), (196, 96)], 28, 32, 30), YELLOW)
    badge_question(img)


def make_is_on_ground(img):
    """Player on ground?: the cube standing on the GD ground."""
    ground(img, 170)
    cube(img, 62, 70, 162, 170, ORANGE, RIM)
    badge_question(img)


def make_player_rotation(img):
    """Player rotation: a tilted cube inside a rotate arrow."""
    part(img, arrow(arc_points(128, 128, 102, 150, 400, 40), 24, 28, 32), CYAN)
    rcube(img, 128, 128, 52, 25)


def make_is_platformer(img):
    """Is Platformer?: the cube over the left / right move buttons."""
    cube(img, 90, 14, 166, 90)
    for x0, pts in ((14, [(84, 124), (84, 184), (40, 154)]), (128, [(158, 124), (158, 184), (202, 154)])):
        part(img, R(x0, 104, x0 + 104, 204, 24), WHITE)
        paint(img, P(pts), INK)
    badge_question(img)


# ---- level info ----------------------------------------------------------------------------

def make_level_name(img):
    """Level name: a level card with text."""
    level_card(img, "Aa")


def make_level_id(img):
    """Level ID: a level card with "ID"."""
    level_card(img, "ID")


def make_level_stars(img):
    """Level stars: a big gold star."""
    star = P(star_points(128, 136, 118, 50))
    part(img, star, GOLD)
    paint(img, oval(96, 104, 20, 10, -35), (255, 255, 255), 0.8)


def make_is_demon(img):
    """Is Demon level?: the horned demon difficulty face."""
    for pts in ([(40, 88), (28, 22), (90, 54)], [(196, 88), (208, 22), (146, 54)]):
        part(img, P(pts), SILVER)
    face = C(118, 126, 92)
    part(img, face, RED)
    for sx in (-1, 1):
        eye = P([(118 + sx * 18, 108), (118 + sx * 70, 86), (118 + sx * 60, 132), (118 + sx * 22, 132)])
        paint(img, eye, (255, 230, 90))
        paint(img, C(118 + sx * 42, 118, 9), BLACK)
    mouth = P([(66, 162), (170, 162), (150, 196), (86, 196)])
    paint(img, mouth, (60, 0, 0))
    for x in (92, 118, 144):
        paint(img, P([(x - 10, 162), (x + 10, 162), (x, 180)]), (255, 255, 255))
    badge_question(img)


def make_level_author(img):
    """Level creator: a person in front of a level block."""
    block = R(122, 16, 240, 134, 12)
    part(img, block, BLUE)
    paint(img, D(R(140, 34, 222, 116, 6), R(152, 46, 210, 104, 4)), (255, 255, 255), 0.8)
    person(img, 92, 58, 42, 150, 80, CYAN)


def make_level_likes(img):
    """Level likes: a thumbs-up hand."""
    palm = R(74, 104, 220, 232, 28)
    thumb = stroke([(106, 124), (118, 70), (136, 48)], 48)
    hand = U(palm, thumb)
    part(img, hand, GREEN)
    for y in (140, 172, 204):
        paint(img, I(R(150, y - 3, 230, y + 3), erode(palm, 4 * S)), BLACK, 0.7)
    part(img, R(18, 108, 80, 236, 10), BLUE)


def make_level_downloads(img):
    """Level downloads: a big down arrow into a tray."""
    part(img, stroke([(36, 156), (36, 222), (220, 222), (220, 156)], 30), SILVER)
    part(img, arrow([(128, 48), (128, 120)], 60, 66, 64), GREEN)


# ---- positions -----------------------------------------------------------------------------

def make_player_x(img):
    """Player X position: the cube over a red horizontal double arrow."""
    cube(img, 72, 22, 184, 134, ORANGE, RIM)
    x_arrow(img, 14, 242, 196, 30)


def make_player_y(img):
    """Player Y position: the cube beside a green vertical double arrow."""
    cube(img, 116, 72, 228, 184, ORANGE, RIM)
    y_arrow(img, 52, 14, 242, 30)


def make_player_vel_y(img):
    """Player Y velocity: the cube shooting up with speed streaks."""
    cube(img, 52, 28, 152, 128, ORANGE, RIM)
    for x, y1 in ((72, 236), (102, 212), (132, 236)):
        part(img, R(x - 9, 150, x + 9, y1, 9), WHITE, THIN)
    part(img, arrow([(198, 222), (198, 68)], 30, 34, 44), CYAN)


def make_mouse_x(img):
    """Mouse X position: a pointer over a red horizontal double arrow."""
    pointer(img, 90, 14, 0.82)
    x_arrow(img, 14, 242, 206, 28)


def make_mouse_y(img):
    """Mouse Y position: a pointer beside a green vertical double arrow."""
    pointer(img, 104, 30, 0.86)
    y_arrow(img, 44, 14, 242, 28)


def make_win_width(img):
    """Screen width: a monitor with a red horizontal double arrow across it."""
    screen(img, (14, 22, 242, 190))
    x_arrow(img, 42, 214, 106, 28)


def make_win_height(img):
    """Screen height: a monitor with a green vertical double arrow across it."""
    screen(img, (14, 22, 242, 190))
    y_arrow(img, 128, 42, 170, 28)


def make_asset_x(img):
    """Asset X position: a picture asset over a red horizontal double arrow."""
    asset_pic(img, (44, 14, 212, 154))
    x_arrow(img, 14, 242, 206, 30)


def make_asset_y(img):
    """Asset Y position: a picture asset beside a green vertical double arrow."""
    asset_pic(img, (100, 58, 242, 198))
    y_arrow(img, 48, 14, 242, 30)


# ---- assets / nodes ------------------------------------------------------------------------

def make_node_exists(img):
    """GD node exists: a node tree with a check badge."""
    for a, b in (((118, 60), (56, 170)), ((118, 60), (150, 170))):
        part(img, stroke([a, b], 16), DARK, THIN)
    part(img, R(76, 18, 160, 90, 14), BLUE)
    part(img, R(14, 140, 98, 212, 14), CYAN)
    part(img, R(110, 140, 194, 212, 14), CYAN)
    badge_check(img)


def make_asset_exists(img):
    """Asset exists: a picture asset with a check badge."""
    asset_pic(img, (14, 22, 222, 200))
    badge_check(img)


def make_asset_hovered(img):
    """Cursor over asset?: a pointer on top of a picture asset."""
    asset_pic(img, (14, 14, 200, 170))
    pointer(img, 96, 86, 0.66)
    badge_question(img)


def make_asset_count(img):
    """Assets in group: a stack of picture assets with a counter."""
    asset_pic(img, (62, 14, 226, 132), THIN + 2)
    asset_pic(img, (38, 50, 202, 168), THIN + 2)
    asset_pic(img, (14, 86, 178, 204))
    count(img, "3", (204, 194))


# ---- time ----------------------------------------------------------------------------------

def make_fps(img):
    """Current FPS: a speedometer dial with the needle in the green."""
    dial = U(I(C(128, 152, 114), R(0, 0, 256, 152)), R(14, 140, 242, 206, 20))
    part(img, dial, DARK)
    for a0, a1, top, bot in ((190, 238, (255, 140, 120), (225, 35, 35)),
                             (244, 296, (255, 250, 150), (255, 200, 20)),
                             (302, 350, (210, 255, 140), (80, 200, 40))):
        fill(img, stroke(arc_points(128, 152, 86, a0, a1, 16), 24), top, bot)
    a = math.radians(-42)
    part(img, stroke([(128, 152), (128 + 84 * math.cos(a), 152 + 84 * math.sin(a))], 14), WHITE, THIN)
    part(img, C(128, 152, 20), GOLD, THIN)
    ink_glyph(img, "FPS", 38, (128, 188), (230, 236, 245))


def make_time(img):
    """Mod uptime (s): a stopwatch next to a mod puzzle piece."""
    stopwatch(img, 116, 136, 82, 120)
    puzzle(img, 196, 198, 0.36)


def make_delta_time(img):
    """Last frame seconds: a film frame with "delta t"."""
    film(img)
    text_glyph(img, "Δt", 104, (128, 126), GOLD, THIN + 2)


def make_clock(img):
    """System clock: a red alarm clock."""
    for cx in (52, 204):
        part(img, C(cx, 54, 34), RED, THIN + 2)
    for a, b in (((76, 196), (50, 236)), ((180, 196), (206, 236))):
        part(img, stroke([a, b], 18), DARK, THIN)
    part(img, C(128, 134, 104), RED)
    face = C(128, 134, 80)
    paint(img, dilate(face, 5 * S), BLACK)
    fill(img, face, WHITE_TOP, WHITE_BOTTOM)
    for deg, ln in ((0, 0.66), (90, 0.5)):
        a = math.radians(deg - 90)
        paint(img, stroke([(128, 134), (128 + 80 * ln * math.cos(a), 134 + 80 * ln * math.sin(a))], 14), INK)
    paint(img, C(128, 134, 11), (225, 35, 35))


# ---- game / system -------------------------------------------------------------------------

def make_screen(img):
    """Current screen: stacked layer windows with an eye badge."""
    window(img, (14, 14, 172, 132), CYAN, rows=False)
    window(img, (52, 70, 226, 206), GOLD)
    badge_eye(img)


def make_beat_energy(img):
    """Beat energy: equalizer bars rising to the beat."""
    bars = ((22, 150, LIME), (76, 92, YELLOW), (130, 36, ORANGE), (184, 120, PINK))
    for x, top, painter in bars:
        part(img, R(x, top, x + 46, 232, 10), painter)
        for y in range(top + 30, 222, 30):
            paint(img, R(x, y - 2, x + 46, y + 2), BLACK, 0.45)


def make_username(img):
    """Player username: a player above a gold name plate."""
    person(img, 128, 18, 40, 150, 66, CYAN)
    part(img, R(14, 150, 242, 236, 22), GOLD)
    paint(img, R(42, 176, 214, 192, 8), (120, 70, 0), 0.8)
    paint(img, R(42, 206, 160, 220, 7), (120, 70, 0), 0.6)


def make_is_editor(img):
    """Is in level editor?: a level block being drawn, with a question badge."""
    block = R(18, 80, 164, 226, 12)
    part(img, block, BLUE)
    paint(img, D(R(40, 102, 142, 204, 6), R(52, 114, 130, 192, 4)), (255, 255, 255), 0.8)
    pencil(img, (124, 132), (K, -K), 132, 22)
    badge_question(img)


def make_total_mods_active(img):
    """Active kernel mods: a mod puzzle piece with a counter."""
    puzzle(img, 112, 120, 0.86)
    count(img, "3")


def make_event_text(img):
    """Event data (text): an event bolt over a text card."""
    part(img, R(14, 92, 216, 232, 20), WHITE)
    ink_glyph(img, "abc", 82, (115, 160))
    bolt(img, 184, 84, 0.56)


def make_event_number(img):
    """Event data (number): an event bolt over a number card."""
    part(img, R(14, 92, 216, 232, 20), WHITE)
    ink_glyph(img, "123", 82, (115, 162))
    bolt(img, 184, 84, 0.56)


def make_is_paused(img):
    """Game is paused?: the orange pause button with a question badge."""
    part(img, C(118, 118, 104), ORANGE)
    for x in (74, 126):
        part(img, R(x, 62, x + 36, 174, 8), WHITE, THIN + 2)
    badge_question(img)


def make_language(img):
    """Paimbnails language: an ES and an EN speech bubble."""
    a = U(R(14, 18, 150, 118, 30), P([(36, 106), (28, 150), (84, 112)]))
    part(img, a, RED)
    text_glyph(img, "ES", 62, (82, 70), WHITE, 4)
    b = U(R(104, 106, 242, 206, 30), P([(220, 194), (228, 238), (172, 200)]))
    part(img, b, BLUE)
    text_glyph(img, "EN", 62, (173, 158), WHITE, 4)


def make_platform(img):
    """Platform: a monitor and a phone."""
    screen(img, (14, 22, 184, 148))
    part(img, R(150, 86, 236, 238, 16), DARK)
    disp = R(162, 104, 224, 212, 6)
    paint(img, dilate(disp, 4 * S), BLACK)
    fill(img, disp, (120, 240, 255), (0, 140, 230))
    paint(img, C(193, 225, 6), (200, 206, 220))


def make_is_safe_mode(img):
    """Safe Mode active?: a protective shield with a question badge."""
    sh = shield_mask(116, 124, 0.92)
    part(img, sh, BLUE)
    inner = shield_mask(116, 128, 0.62)
    paint(img, dilate(inner, 5 * S), BLACK)
    fill(img, inner, (230, 240, 255), (160, 190, 230))
    badge_question(img)


ICONS = {
    "sensor.percent": make_percent,
    "sensor.best_percent": make_best_percent,
    "sensor.is_new_best": make_is_new_best,
    "sensor.attempts": make_attempts,
    "sensor.deaths_session": make_deaths_session,
    "sensor.is_practice": make_is_practice,
    "sensor.gamemode": make_gamemode,
    "sensor.is_mini": make_is_mini,
    "sensor.is_dual": make_is_dual,
    "sensor.is_upside_down": make_is_upside_down,
    "sensor.level_name": make_level_name,
    "sensor.level_id": make_level_id,
    "sensor.level_stars": make_level_stars,
    "sensor.is_demon": make_is_demon,
    "sensor.is_platformer": make_is_platformer,
    "sensor.player_x": make_player_x,
    "sensor.player_y": make_player_y,
    "sensor.player_vel_y": make_player_vel_y,
    "sensor.mouse_x": make_mouse_x,
    "sensor.mouse_y": make_mouse_y,
    "sensor.win_width": make_win_width,
    "sensor.win_height": make_win_height,
    "sensor.node_exists": make_node_exists,
    "sensor.asset_x": make_asset_x,
    "sensor.asset_y": make_asset_y,
    "sensor.fps": make_fps,
    "sensor.time": make_time,
    "sensor.screen": make_screen,
    "sensor.beat_energy": make_beat_energy,
    "sensor.username": make_username,
    "sensor.is_editor": make_is_editor,
    "sensor.total_mods_active": make_total_mods_active,
    "sensor.event_text": make_event_text,
    "sensor.event_number": make_event_number,
    "sensor.asset_exists": make_asset_exists,
    "sensor.asset_hovered": make_asset_hovered,
    "sensor.asset_count": make_asset_count,
    "sensor.time_in_attempt": make_time_in_attempt,
    "sensor.jumps_attempt": make_jumps_attempt,
    "sensor.player_rotation": make_player_rotation,
    "sensor.is_on_ground": make_is_on_ground,
    "sensor.level_author": make_level_author,
    "sensor.level_likes": make_level_likes,
    "sensor.level_downloads": make_level_downloads,
    "sensor.is_paused": make_is_paused,
    "sensor.clock": make_clock,
    "sensor.delta_time": make_delta_time,
    "sensor.language": make_language,
    "sensor.platform": make_platform,
    "sensor.is_safe_mode": make_is_safe_mode,
}
