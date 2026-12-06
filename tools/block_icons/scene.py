"""Scene (assets / nodes) and Gameplay Safe Mode block icons. See common.py for the vocabulary.

Every asset.* icon uses the same 'asset' motif: a white picture tile with a little GD scene
(sky, sun, hills) inside, i.e. a sprite placed in the scene. The action is what changes.
Gameplay icons use the player cube plus the physical quantity they change.
"""
from PIL import Image, ImageChops, ImageDraw

from common import *  # noqa: F401,F403


# ---- local helpers -------------------------------------------------------------------------

def tile(img, x0, y0, x1, y1, rim=RIM):
    """The asset motif: white picture tile with a GD scene inside."""
    w = x1 - x0
    part(img, R(x0, y0, x1, y1, w * 0.12), WHITE, rim)
    m = w * 0.1
    pic = R(x0 + m, y0 + m, x1 - m, y1 - m, w * 0.06)
    paint(img, dilate(pic, 4 * S), BLACK)
    scene_in(img, pic)


def layer(fn):
    """Draw with fn on a fresh canvas and return it, so it can be transformed / faded."""
    im = canvas()
    fn(im)
    return im


def put(img, im, alpha=1.0, rotate=0, center=(128, 128)):
    """Composite a layer onto img with an opacity and an optional rotation around center."""
    if rotate:
        im = im.rotate(rotate, resample=Image.BICUBIC, center=(center[0] * S, center[1] * S))
    if alpha < 1:
        a = im.getchannel("A").point(lambda v: int(v * alpha))
        im = im.copy()
        im.putalpha(a)
    img.alpha_composite(im)


def drop(img, cx, cy, r, painter=PINK, rim=RIM):
    """Paint drop (tint): circle with a pointed top."""
    m = U(C(cx, cy, r), P([(cx - r * 0.86, cy - r * 0.5), (cx, cy - r * 2.0), (cx + r * 0.86, cy - r * 0.5)]))
    part(img, m, painter, rim)
    paint(img, oval(cx - r * 0.4, cy - r * 0.1, r * 0.18, r * 0.32, 20), (255, 255, 255), 0.75)


def pointer(img, x, y, scale=1.0, painter=WHITE, rim=RIM):
    """Mouse pointer with its tip at (x, y)."""
    pts = [(0, 0), (0, 128), (30, 100), (52, 142), (76, 132), (56, 90), (98, 90)]
    part(img, P([(x + px * scale, y + py * scale) for px, py in pts]), painter, rim)


def checker(img, box, cell, a=(235, 238, 245), b=(150, 160, 178)):
    """Checkerboard (transparency) inside a rounded box with the black outline."""
    x0, y0, x1, y1 = box
    m = R(x0, y0, x1, y1, 14)
    paint(img, dilate(m, RIM * S), BLACK)
    paint(img, m, a)
    sq = blank()
    d = ImageDraw.Draw(sq)
    for row in range(int((y1 - y0) / cell) + 1):
        for col in range(int((x1 - x0) / cell) + 1):
            if (row + col) % 2:
                xx, yy = x0 + col * cell, y0 + row * cell
                d.rectangle((xx * S, yy * S, (xx + cell) * S, (yy + cell) * S), fill=255)
    paint(img, I(sq, m), b)


# ---- asset icons ---------------------------------------------------------------------------

def make_spawn(img):
    """Colocar Asset: the picture tile with a plus badge."""
    tile(img, 18, 18, 204, 204)
    badge_plus(img)


def make_move(img):
    """Mover Asset: the tile with the four-way move arrows."""
    for deg in (0, 90, 180, 270):
        a = math.radians(deg)
        ux, uy = math.cos(a), math.sin(a)
        part(img, arrow([(128 + ux * 60, 128 + uy * 60), (128 + ux * 84, 128 + uy * 84)], 24, 30, 30), GREEN, THIN + 2)
    tile(img, 66, 66, 190, 190, THIN + 3)


def make_scale(img):
    """Escalar Asset: a small tile, its bigger selection frame and a diagonal grow arrow."""
    frame = D(R(28, 28, 228, 228, 16), R(46, 46, 210, 210, 10))
    part(img, frame, CYAN, THIN + 1)
    for x, y in ((28, 28), (228, 28), (28, 228), (228, 228)):
        part(img, R(x - 16, y - 16, x + 16, y + 16, 5), WHITE, THIN)
    tile(img, 52, 104, 152, 204, THIN + 3)
    part(img, arrow([(142, 114), (182, 74)], 22, 26, 26), GREEN, THIN + 2)


def make_rotate(img):
    """Rotar Asset: a tilted tile with a curved rotation arrow."""
    t = layer(lambda im: tile(im, 62, 62, 194, 194, THIN + 3))
    put(img, t, rotate=22)
    part(img, arrow(arc_points(128, 128, 104, 150, 330, 32), 22, 27, 28), GREEN, THIN + 1)


def make_tint(img):
    """Tenir Asset: a pink-tinted tile with a paint drop."""
    tile(img, 14, 14, 186, 186)
    paint(img, R(31, 31, 169, 169, 10), (255, 60, 170), 0.42)
    drop(img, 190, 196, 42)


def make_set_visible(img):
    """Mostrar/Ocultar Asset: the tile with a large eye crossed by a slash."""
    tile(img, 14, 14, 186, 186)
    cx, cy = 166, 186
    eye = I(C(cx, cy + 50, 88), C(cx, cy - 50, 88))
    part(img, eye, WHITE)
    paint(img, C(cx, cy, 24), INK)
    paint(img, C(cx - 8, cy - 8, 8), (255, 255, 255))
    part(img, stroke([(cx - 48, cy - 44), (cx + 48, cy + 44)], 18), RED, THIN)


def make_set_button(img):
    """Modo Boton de Asset: a pointer clicking the tile."""
    tile(img, 14, 14, 176, 176)
    for a in (200, 235, 270):
        r = math.radians(a)
        part(img, stroke([(128 + 30 * math.cos(r), 108 + 30 * math.sin(r)),
                          (128 + 56 * math.cos(r), 108 + 56 * math.sin(r))], 12), GOLD, THIN)
    pointer(img, 132, 110, 0.88)


def _infinity(cx, cy, a, w):
    pts = []
    for i in range(97):
        t = i * math.tau / 96
        s = 1 + math.sin(t) ** 2
        pts.append((cx + a * math.cos(t) / s, cy + a * math.sin(t) * math.cos(t) / s))
    return stroke(pts, w)


def make_animate_loop(img):
    """Animacion continua: the tile over an endless (infinity) loop."""
    tile(img, 60, 16, 196, 152)
    part(img, _infinity(128, 192, 96, 24), CYAN)


def make_remove(img):
    """Quitar Asset: the tile with the delete badge."""
    tile(img, 18, 18, 204, 204)
    badge_x(img)


def make_move_by(img):
    """Mover Asset por (dX, dY): a ghost tile, an offset arrow and the moved tile."""
    ghost = layer(lambda im: tile(im, 14, 14, 116, 116, THIN + 3))
    put(img, ghost, 0.45)
    part(img, arrow([(70, 132), (70, 172), (112, 172)], 20, 24, 24), GREEN, THIN + 1)
    part(img, arrow([(132, 70), (172, 70), (172, 112)], 20, 24, 24), GREEN, THIN + 1)
    tile(img, 130, 130, 240, 240, THIN + 3)


def make_set_z(img):
    """Capa Z de Asset: two stacked tiles with an up/down order arrow."""
    tile(img, 14, 14, 134, 134, THIN + 3)
    tile(img, 64, 64, 184, 184, THIN + 3)
    part(img, arrow([(216, 128), (216, 58)], 24, 28, 28), GREEN, THIN + 1)
    part(img, arrow([(216, 128), (216, 198)], 24, 28, 28), ORANGE, THIN + 1)


def make_set_sprite(img):
    """Cambiar Sprite de Asset: the tile and a star sprite with swap arrows."""
    tile(img, 14, 14, 128, 128, THIN + 3)
    part(img, R(128, 128, 242, 242, 14), PURPLE, THIN + 3)
    part(img, P(star_points(185, 187, 44, 19)), GOLD, THIN)
    part(img, arrow(arc_points(100, 156, 62, 180, 90, 16), 18, 22, 22), GREEN, THIN + 1)
    part(img, arrow(arc_points(156, 100, 62, 0, -90, 16), 18, 22, 22), GREEN, THIN + 1)


def make_label(img):
    """Texto en Escena (X, Y): bold letters over a position pin."""
    text_glyph(img, "Aa", 132, (112, 96), WHITE)
    pin = U(C(190, 172, 34), P([(160, 186), (220, 186), (190, 242)]))
    part(img, pin, RED)
    paint(img, dilate(C(190, 170, 13), 3 * S), BLACK)
    paint(img, C(190, 170, 13), (255, 255, 255))


def make_fade(img):
    """Fundir Asset: three copies of the tile fading out."""
    for i, alpha in ((2, 0.25), (1, 0.55)):
        t = layer(lambda im, i=i: tile(im, 14 + i * 50, 14, 134 + i * 50, 134, THIN + 3))
        put(img, t, alpha)
    tile(img, 14, 14, 134, 134, THIN + 3)
    part(img, arrow([(44, 196), (212, 196)], 26, 30, 30), WHITE, THIN + 1)


def make_bounce(img):
    """Rebotar Asset: the tile in the air over its bouncing trail."""
    part(img, R(14, 222, 242, 240, 8), WHITE, THIN)
    for x0, x1, h in ((22, 108, 96), (108, 170, 58)):
        cx, r = (x0 + x1) / 2, (x1 - x0) / 2
        pts = [(cx + r * math.cos(math.radians(a)), 212 - h * math.sin(math.radians(a))) for a in range(180, -1, -10)]
        part(img, stroke(pts, 16), CYAN, THIN)
    tile(img, 146, 44, 240, 138, THIN + 3)


def make_shake(img):
    """Sacudir Asset: a tilted tile with vibration lines on both sides."""
    t = layer(lambda im: tile(im, 58, 50, 198, 190, THIN + 3))
    put(img, t, rotate=-10)
    for side in (-1, 1):
        for i, (dy, ln) in enumerate(((-40, 26), (0, 38), (40, 26))):
            x = 128 + side * 98
            part(img, stroke([(x, 120 + dy - ln / 2), (x + side * 14, 120 + dy + ln / 2)], 12), GOLD, THIN)
    part(img, R(40, 216, 216, 236, 8), WHITE, THIN)


def make_pulse_once(img):
    """Latido de Asset: the tile popping out, with burst rays at its corners."""
    tile(img, 58, 58, 198, 198)
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        a, b = (128 + sx * 82, 128 + sy * 82), (128 + sx * 100, 128 + sy * 100)
        part(img, stroke([a, b], 18), GOLD, THIN + 1)
    for sx, sy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
        a, b = (128 + sx * 88, 128 + sy * 88), (128 + sx * 106, 128 + sy * 106)
        part(img, stroke([a, b], 14), GOLD, THIN + 1)


def make_flip(img):
    """Voltear Asset: the tile and its mirror image across a dashed axis."""
    t = layer(lambda im: tile(im, 14, 72, 116, 200, THIN + 3))
    img.alpha_composite(t)
    img.alpha_composite(t.transpose(Image.FLIP_LEFT_RIGHT))
    for y in (68, 108, 148, 188):
        part(img, R(122, y, 134, y + 24, 5), WHITE, 4)
    part(img, U(arrow([(128, 38), (40, 38)], 20, 24, 24), arrow([(128, 38), (216, 38)], 20, 24, 24)), GREEN, THIN + 1)


def make_follow_mouse(img):
    """Asset sigue el cursor: the tile chasing the pointer, with speed lines."""
    tile(img, 14, 100, 150, 236, THIN + 3)
    part(img, arrow([(126, 116), (160, 82)], 20, 24, 24), GREEN, THIN + 1)
    pointer(img, 158, 14, 0.86)


def make_clone(img):
    """Clonar Asset: a tile and its copy, with the plus badge."""
    ghost = layer(lambda im: tile(im, 14, 14, 154, 154, THIN + 3))
    put(img, ghost, 0.6)
    tile(img, 64, 64, 204, 204, THIN + 3)
    badge_plus(img)


# ---- scene nodes ---------------------------------------------------------------------------

def _node_window(img):
    """A GD screen (window) with one of its nodes highlighted by a selection frame."""
    window(img, (14, 18, 214, 206), BLUE, rows=False)
    part(img, R(36, 70, 120, 120, 12), GREEN, THIN)
    part(img, R(136, 70, 192, 120, 12), PINK, THIN)
    sel = D(R(28, 132, 156, 196, 10), R(38, 142, 146, 186, 6))
    part(img, sel, GOLD, 4)
    part(img, R(46, 150, 138, 178, 8), GOLD, THIN)


def make_modify_node(img):
    """Modificar Nodo: a GD screen with a selected node and the pencil badge."""
    _node_window(img)
    badge_pencil(img)


def make_restore_node(img):
    """Restaurar Nodo: a GD screen with a selected node and the reset badge."""
    _node_window(img)
    badge_reset(img)


def make_goto_layer(img):
    """Ir a Pantalla: a back screen, the front screen and the go arrow."""
    window(img, (14, 14, 170, 140), GOLD, rows=False)
    window(img, (52, 64, 222, 206), CYAN)
    badge_arrow(img)


# ---- gameplay (Safe Mode) ------------------------------------------------------------------

def make_set_timescale(img):
    """Velocidad del juego: a speedometer above the player cube."""
    cx, cy, r = 128, 140, 112
    dial = I(C(cx, cy, r), R(0, 0, 256, cy + 18))
    part(img, U(dial, R(cx - r, cy, cx + r, cy + 18, 0)), DARK)
    for a0, a1, rgb in ((180, 240, GREEN), (240, 300, YELLOW), (300, 360, RED)):
        rgb(img, stroke(arc_points(cx, cy, r - 24, a0 + 4, a1 - 4, 16), 20))
    a = math.radians(305)
    part(img, stroke([(cx, cy), (cx + 82 * math.cos(a), cy + 82 * math.sin(a))], 16), WHITE, THIN)
    part(img, C(cx, cy, 18), SILVER, THIN)
    cube(img, 90, 172, 166, 242, GREEN, THIN + 3)


def make_set_player_scale(img):
    """Escala del jugador: a small cube growing into a big one."""
    cube(img, 14, 158, 82, 226, GREEN, THIN + 3)
    cube(img, 106, 30, 236, 160, GREEN, RIM)
    part(img, arrow([(62, 150), (102, 110)], 22, 26, 26), WHITE, THIN + 2)


def make_set_gravity_mult(img):
    """Gravedad custom: the cube pulled down by a big gravity arrow onto the ground."""
    part(img, R(14, 216, 242, 240, 8), WHITE, THIN)
    cube(img, 22, 18, 128, 124, GREEN, THIN + 3)
    part(img, arrow([(188, 40), (188, 150)], 44, 46, 50), PURPLE)
    for y in (146, 172):
        part(img, R(40, y, 110, y + 14, 7), WHITE, THIN)


def make_set_player_tint(img):
    """Color del jugador: the cube tinted pink with a paint drop."""
    cube(img, 16, 16, 186, 186, PINK, RIM)
    drop(img, 190, 196, 42, YELLOW)


def make_set_player_opacity(img):
    """Opacidad del jugador: a see-through cube over a checkerboard."""
    checker(img, (18, 18, 238, 238), 44)
    c = layer(lambda im: cube(im, 46, 46, 210, 210, GREEN, RIM))
    put(img, c, 0.55)


def make_reset_sandbox(img):
    """Restaurar fisicas Sandbox: the player cube with the reset badge."""
    cube(img, 18, 18, 204, 204, GREEN, RIM)
    badge_reset(img)


ICONS = {
    "asset.spawn": make_spawn,
    "asset.move": make_move,
    "asset.scale": make_scale,
    "asset.rotate": make_rotate,
    "asset.tint": make_tint,
    "asset.set_visible": make_set_visible,
    "asset.set_button": make_set_button,
    "asset.animate_loop": make_animate_loop,
    "asset.remove": make_remove,
    "scene.modify_node": make_modify_node,
    "scene.restore_node": make_restore_node,
    "scene.goto_layer": make_goto_layer,
    "gameplay.set_timescale": make_set_timescale,
    "gameplay.set_player_scale": make_set_player_scale,
    "gameplay.set_gravity_mult": make_set_gravity_mult,
    "gameplay.set_player_tint": make_set_player_tint,
    "gameplay.set_player_opacity": make_set_player_opacity,
    "gameplay.reset_sandbox": make_reset_sandbox,
    "asset.move_by": make_move_by,
    "asset.set_z": make_set_z,
    "asset.set_sprite": make_set_sprite,
    "asset.label": make_label,
    "asset.fade": make_fade,
    "asset.bounce": make_bounce,
    "asset.shake": make_shake,
    "asset.pulse_once": make_pulse_once,
    "asset.flip": make_flip,
    "asset.follow_mouse": make_follow_mouse,
    "asset.clone": make_clone,
}
