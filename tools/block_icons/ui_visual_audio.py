"""UI & HUD, Visual effects and Audio block icons. See common.py for the shared vocabulary."""
from PIL import Image, ImageChops, ImageDraw

from common import *  # noqa: F401,F403


# ---- local helpers -------------------------------------------------------------------------

def hud_screen(img, box=(14, 18, 242, 190)):
    """The game screen with its stand; HUD blocks draw on its dark blue display."""
    return screen(img, box)


def scene_screen(img, box=(14, 26, 242, 230), painter=DARK):
    """Screen frame (no stand) showing a level scene; visual FX blocks draw over it."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, 18), painter)
    disp = R(x0 + 16, y0 + 16, x1 - 16, y1 - 16, 8)
    paint(img, dilate(disp, 4 * S), BLACK)
    scene_in(img, disp)
    return disp


def burst(cx, cy, ro, ri, n=12, rot=-math.pi / 2):
    pts = []
    for i in range(n * 2):
        r = ro if i % 2 == 0 else ri
        a = rot + i * math.pi / n
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return P(pts)


def masked_alpha(mask, alpha_img):
    return ImageChops.multiply(mask, alpha_img)


def hgrad(x0, x1):
    """L mask: 0 left of x0 rising to 255 right of x1."""
    g = Image.new("L", (N, N), 0)
    d = ImageDraw.Draw(g)
    for x in range(N):
        t = (x / S - x0) / max(x1 - x0, 1)
        d.line([(x, 0), (x, N)], fill=int(255 * min(1, max(0, t))))
    return g


def radial(cx, cy, rx, ry, inner=0.35):
    """L mask: 0 in the middle, 255 at the outer ellipse and beyond."""
    g = Image.new("L", (N, N), 255)
    d = ImageDraw.Draw(g)
    steps = 40
    for i in range(steps + 1):
        t = 1 - i / steps                     # 1 outside .. 0 center
        k = inner + (1 - inner) * t
        v = int(255 * min(1, t * 1.15))
        d.ellipse(((cx - rx * k) * S, (cy - ry * k) * S, (cx + rx * k) * S, (cy + ry * k) * S), fill=v)
    return g


def hud_label(img, cx, cy, size=88, painter=WHITE):
    """A HUD text label: bold 'Aa'."""
    return text_glyph(img, "Aa", size, (cx, cy), painter, THIN)


def note(img, x=40, y=150, scale=1.0, painter=GOLD):
    """Eighth note with the head centered near (x, y)."""
    s = scale
    eighth_note(img, (x, y), x + 18 * s, y - 120 * s, painter, rx=38 * s, ry=28 * s)


def play_disk(img, cx=BX, cy=BY, r=BR):
    part(img, C(cx, cy, r), GREEN, THIN + 2)
    part(img, P([(cx - r * 0.3, cy - r * 0.5), (cx - r * 0.3, cy + r * 0.5), (cx + r * 0.52, cy)]), WHITE, 4)


def vslider(img, x, y0, y1, knob):
    part(img, R(x - 13, y0, x + 13, y1, 13), DARK)
    paint(img, R(x - 6, knob, x + 6, y1 - 8, 6), (120, 230, 80))
    part(img, R(x - 34, knob - 18, x + 34, knob + 18, 10), GOLD, THIN + 2)


def camera(img, box=(20, 72, 236, 216)):
    x0, y0, x1, y1 = box
    w = x1 - x0
    part(img, U(R(x0, y0, x1, y1, 22), R(x0 + w * 0.2, y0 - 26, x0 + w * 0.48, y0 + 10, 8)), DARK)
    cx, cy, r = (x0 + x1) / 2, (y0 + y1) / 2 + 4, (y1 - y0) * 0.36
    part(img, C(cx, cy, r), SILVER, THIN + 2)
    lens = C(cx, cy, r * 0.66)
    paint(img, dilate(lens, 4 * S), BLACK)
    fill(img, lens, (120, 240, 255), (0, 120, 220))
    paint(img, oval(cx - r * 0.22, cy - r * 0.24, r * 0.2, r * 0.12, -40), (255, 255, 255), 0.85)
    part(img, R(x1 - w * 0.2, y0 + 14, x1 - w * 0.08, y0 + 32, 5), GOLD, 4)
    return cx, cy


# ---- UI ------------------------------------------------------------------------------------

def make_notify(img):
    """Mostrar notificacion: a ringing notification bell."""
    body = U(I(E(56, 34, 200, 190), R(0, 0, 256, 120)), P([(56, 112), (200, 112), (222, 190), (34, 190)]),
             R(24, 180, 232, 204, 12))
    part(img, C(128, 216, 22), GOLD)
    part(img, body, GOLD)
    part(img, C(128, 30, 14), GOLD, THIN + 1)
    paint(img, oval(94, 88, 14, 30, 18), (255, 255, 255), 0.6)
    for a0, a1 in ((-62, -22), (202, 242)):
        part(img, stroke(arc_points(128, 112, 112, a0, a1, 12), 14), WHITE, THIN)


def make_banner(img):
    """Banner cinematografico: a red ribbon banner with a gold star."""
    for sgn in (-1, 1):
        x_out, x_in = 128 + sgn * 114, 128 + sgn * 70
        tail = P([(x_in, 96), (x_out, 96), (x_out - sgn * 28, 148), (x_out, 200), (x_in, 200)])
        part(img, tail, solid((240, 90, 80), (180, 20, 30), (90, 0, 0)))
        fold = P([(x_in, 176), (128 + sgn * 100, 200), (x_in, 200)])
        paint(img, fold, (90, 0, 10))
    part(img, R(30, 50, 226, 178, 14), RED)
    paint(img, R(44, 62, 212, 74, 6), (255, 255, 255), 0.35)
    part(img, P(star_points(128, 118, 56, 24)), GOLD, THIN + 2)


def make_hud_text(img):
    """Texto HUD: a text label on the game screen, being set."""
    hud_screen(img)
    hud_label(img, 112, 100, 96)
    badge_pencil(img)


def make_hud_bar(img):
    """Barra HUD: a progress bar on the game screen, being set."""
    hud_screen(img)
    part(img, R(42, 78, 214, 128, 25), DARK, THIN)
    GREEN(img, R(52, 88, 150, 118, 15))
    paint(img, R(62, 92, 138, 98, 3), (255, 255, 255), 0.5)
    badge_pencil(img)


def make_hud_animate(img):
    """Animar HUD: a text label bouncing with motion lines."""
    hud_screen(img)
    hud_label(img, 128, 92, 92, GOLD)
    for sgn in (-1, 1):
        for i, r in enumerate((76, 98)):
            pts = arc_points(128, 92, r, -32, 32, 10) if sgn > 0 else arc_points(128, 92, r, 148, 212, 10)
            paint(img, stroke(pts, 9), (255, 255, 255), 0.9 - i * 0.3)


def make_hud_remove(img):
    """Ocultar HUD: a text label on the screen with the delete badge."""
    hud_screen(img)
    hud_label(img, 112, 100, 96)
    badge_x(img)


def make_clear_huds(img):
    """Limpiar todos mis HUDs: two stacked screens full of HUD items, cleared."""
    screen(img, (52, 10, 242, 150), stand=False)
    disp = hud_screen(img, (14, 56, 204, 204))
    text_glyph(img, "Aa", 54, (74, 98), WHITE, THIN)
    part(img, R(36, 132, 180, 160, 14), DARK, 4)
    GREEN(img, R(42, 138, 120, 154, 8))
    paint(img, I(disp, R(130, 86, 168, 108, 6)), (255, 214, 60))
    badge_x(img)


def make_menu_button(img):
    """Anadir boton en Menu: a menu window gaining a green button."""
    window(img, (14, 18, 234, 214), CYAN, rows=False)
    part(img, R(44, 86, 196, 160, 30), GREEN)
    paint(img, R(62, 96, 178, 106, 5), (255, 255, 255), 0.45)
    part(img, P(star_points(120, 126, 26, 11)), WHITE, 4)
    badge_plus(img)


def make_hud_opacity(img):
    """Opacidad HUD: a disk half solid, half transparent (checkerboard)."""
    disk = C(118, 118, 100)
    paint(img, dilate(disk, RIM * S), BLACK)
    right = I(disk, R(118, 0, 256, 256))
    fill(img, right, (250, 252, 255), (215, 222, 235))
    checks = Image.new("L", (N, N), 0)
    d = ImageDraw.Draw(checks)
    cell = 33
    for row in range(8):
        for col in range(8):
            if (row + col) % 2 == 0:
                x, y = 118 + col * cell - cell * 4, 18 + row * cell
                d.rectangle((x * S, y * S, (x + cell) * S, (y + cell) * S), fill=255)
    paint(img, I(right, checks), (160, 172, 190))
    GOLD(img, I(disk, R(0, 0, 118, 256)))
    paint(img, I(disk, R(115, 0, 121, 256)), BLACK)
    badge_pencil(img)


def make_alert(img):
    """Mostrar popup alerta: a popup window with a big exclamation mark."""
    window(img, (14, 14, 242, 238), RED, rows=False)
    text_glyph(img, "!", 150, (128, 140), GOLD)


def make_ask(img):
    """Preguntar Si / No: a popup with a green yes and a red no button."""
    window(img, (14, 22, 242, 230), BLUE, rows=False)
    for x0, painter in ((30, GREEN), (134, RED)):
        part(img, R(x0, 104, x0 + 92, 196, 22), painter, THIN + 2)
    part(img, stroke([(52, 150), (72, 172), (102, 128)], 18), WHITE, 4)
    part(img, U(stroke([(158, 128), (198, 172)], 18), stroke([(198, 128), (158, 172)], 18)), WHITE, 4)


def make_floating_text(img):
    """Texto emergente: a '+1' rising up with motion streaks."""
    for i, y in enumerate((184, 228)):
        part(img, stroke([(84, y), (128, y - 30), (172, y)], 20), WHITE if i == 0 else SILVER, THIN)
    text_glyph(img, "+1", 150, (128, 88), GREEN)


def make_progress_toast(img):
    """Aviso con Progreso: a toast with a percent icon and a progress bar."""
    part(img, R(14, 62, 242, 194, 40), WHITE)
    part(img, C(76, 128, 46), GOLD, THIN + 1)
    text_glyph(img, "%", 58, (76, 130), WHITE, 4)
    paint(img, R(136, 88, 214, 104, 8), ROW)
    part(img, R(136, 128, 222, 160, 14), DARK, 4)
    GREEN(img, R(142, 134, 196, 154, 10))


def make_caption(img):
    """Subtitulo inferior: a scene with a subtitle strip at the bottom."""
    scene_screen(img)
    paint(img, R(34, 140, 222, 204, 14), (10, 10, 16), 0.85)
    paint(img, R(52, 160, 204, 184, 11), (255, 255, 255))


def make_countdown(img):
    """Cuenta regresiva HUD: a stopwatch counting down from 3."""
    part(img, U(R(108, 8, 148, 34, 6), R(120, 26, 136, 44)), SILVER, THIN + 1)
    part(img, C(128, 140, 104), DARK)
    ring = stroke(arc_points(128, 140, 84, -90, 170, 40), 22)
    part(img, ring, GOLD, THIN)
    text_glyph(img, "3", 120, (128, 146), WHITE, THIN + 2)


def make_typewriter(img):
    """Texto maquina de escribir: letters being typed with a blinking caret."""
    part(img, R(14, 36, 242, 220, 18), WHITE)
    ink_glyph(img, "Ab", 120, (104, 132))
    part(img, R(184, 66, 204, 196, 6), BLUE, THIN)


# ---- Visual --------------------------------------------------------------------------------

def make_screen_tint(img):
    """Tinte de pantalla: the scene washed with a pink tint, and a paint drop."""
    disp = scene_screen(img)
    paint(img, disp, (255, 40, 120), 0.55)
    drop = U(C(196, 194, 40), P([(196, 128), (166, 180), (226, 180)]))
    part(img, drop, PINK, THIN + 2)
    paint(img, oval(182, 190, 9, 14, 20), (255, 255, 255), 0.7)


def make_flash(img):
    """Destello rapido: a white-hot burst flashing over the screen."""
    disp = scene_screen(img)
    paint(img, disp, (255, 255, 255), 0.65)
    star = burst(128, 128, 104, 52, 10)
    part(img, star, YELLOW, THIN + 2)
    paint(img, burst(128, 128, 62, 32, 10), (255, 255, 240))


def make_camera_shake(img):
    """Sacudir camara: a camera shaking with motion lines on both sides."""
    camera(img, (40, 74, 216, 206))
    for sgn in (-1, 1):
        for r in (106, 126):
            pts = arc_points(128, 142, r, -30, 30, 10) if sgn > 0 else arc_points(128, 142, r, 150, 210, 10)
            part(img, stroke(pts, 11), WHITE, THIN)


def make_camera_zoom(img):
    """Zoom de camara: viewfinder corners around a zoom-in magnifier."""
    for cx, cy, dx, dy in ((26, 26, 1, 1), (230, 26, -1, 1), (26, 230, 1, -1), (230, 230, -1, -1)):
        part(img, stroke([(cx, cy + dy * 52), (cx, cy), (cx + dx * 52, cy)], 18), WHITE, THIN)
    handle = axis_poly((140, 140), (K, K), [(0, -15), (64, -15), (64, 15), (0, 15)])
    part(img, U(handle, C(140 + 64 * K, 140 + 64 * K, 15)), GOLD)
    part(img, C(114, 114, 64), SILVER)
    lens = C(114, 114, 46)
    paint(img, dilate(lens, 5 * S), BLACK)
    fill(img, lens, (120, 240, 255), (0, 140, 230))
    part(img, U(R(106, 88, 122, 140, 4), R(88, 106, 140, 122, 4)), WHITE, 4)


def make_shader_fx(img):
    """Efecto visual / Shader: a glitched screen with shifted color bands."""
    disp = scene_screen(img)
    bands = ((60, 86, 48, (255, 40, 200)), (104, 124, -30, (0, 240, 255)), (150, 176, 40, (255, 230, 40)))
    for y0, y1, dx, rgb in bands:
        band = I(disp, R(30 + max(dx, 0), y0, 226 + min(dx, 0), y1))
        paint(img, band, rgb, 0.9)
        paint(img, I(disp, R(30, y1, 226, y1 + 5)), BLACK, 0.6)
    sparkle(img, 196, 196, 46, WHITE)


def make_particles(img):
    """Explosion de particulas: confetti bursting out of a star."""
    painters = (PINK, CYAN, GREEN, ORANGE, BLUE, PURPLE, RED, YELLOW)
    for i, painter in enumerate(painters):
        a = math.radians(i * 45 - 90)
        x, y = 128 + 92 * math.cos(a), 128 + 92 * math.sin(a)
        shape = C(x, y, 19) if i % 2 == 0 else oval(x, y, 22, 12, i * 45 + 45)
        part(img, shape, painter, THIN)
    sparkle(img, 128, 128, 66, GOLD)


def make_rainbow_hud(img):
    """HUD Arcoiris: the level percent sign painted in rainbow stripes."""
    mark = glyph("%", 210, (128, 124))
    paint(img, dilate(mark, RIM * S), BLACK)
    x0, y0, x1, y1 = (v / S for v in mark.getbbox())
    colors = ((255, 70, 90), (255, 160, 40), (255, 230, 60), (90, 220, 80), (40, 190, 255), (170, 90, 255))
    h = (y1 - y0) / len(colors)
    for i, rgb in enumerate(colors):
        top = tuple(min(255, v + 50) for v in rgb)
        fill(img, I(mark, R(0, y0 + i * h, 256, y0 + (i + 1) * h + 1)), top, rgb)


def make_clear_fx(img):
    """Limpiar efectos visuales: magic sparkles with the clear badge."""
    sparkle(img, 100, 104, 90, GOLD, RIM)
    sparkle(img, 200, 50, 38, CYAN)
    sparkle(img, 44, 210, 30, PINK)
    badge_x(img)


def make_vignette_pulse(img):
    """Pulso de Vineta: a scene with a dark purple vignette closing in."""
    disp = scene_screen(img)
    vig = masked_alpha(disp, radial(128, 128, 118, 106, 0.2))
    paint(img, vig, (40, 10, 80), 0.97)


def make_chromatic_burst(img):
    """Estallido Cromatico: a star split into red and cyan color fringes."""
    pts = star_points(128, 132, 92, 40)
    shift = lambda dx: P([(x + dx, y) for x, y in pts])  # noqa: E731
    left, right, mid = shift(-18), shift(18), P(pts)
    paint(img, dilate(U(left, right), RIM * S), BLACK)
    paint(img, right, (255, 40, 80))
    paint(img, D(left, right), (0, 230, 255))
    paint(img, I(left, right), (0, 230, 255))
    paint(img, dilate(mid, 3 * S), BLACK, 0.6)
    fill(img, mid, WHITE_TOP, WHITE_BOTTOM)


def make_confetti_at(img):
    """Particulas en (X, Y): confetti bursting at a crosshair target."""
    ring = D(C(128, 128, 104), C(128, 128, 84))
    ticks = U(R(120, 8, 136, 56, 4), R(120, 200, 136, 248, 4), R(8, 120, 56, 136, 4), R(200, 120, 248, 136, 4))
    part(img, U(ring, ticks), RED, THIN + 1)
    for i, painter in enumerate((CYAN, GREEN, PINK, YELLOW)):
        a = math.radians(i * 90 - 45)
        part(img, C(128 + 50 * math.cos(a), 128 + 50 * math.sin(a), 14), painter, THIN)
    sparkle(img, 128, 128, 44, GOLD)


def make_letterbox(img):
    """Barras de cine: a scene with black cinema bars top and bottom."""
    disp = scene_screen(img, painter=SILVER)
    paint(img, I(disp, R(0, 0, 256, 84)), (8, 8, 12))
    paint(img, I(disp, R(0, 172, 256, 256)), (8, 8, 12))
    for y in (84, 172):
        paint(img, I(disp, R(0, y - 2, 256, y + 2)), (255, 255, 255), 0.5)


def make_mouse_trail(img):
    """Estela del cursor: a pointer leaving a trail of sparkles."""
    for (x, y, r), painter in zip(((40, 214, 16), (76, 178, 22), (110, 144, 28)), (PINK, CYAN, GOLD)):
        sparkle(img, x, y, r * 1.6, painter, THIN)
    pointer = P([(126, 22), (126, 186), (164, 150), (188, 206), (216, 194), (192, 140), (240, 140)])
    part(img, pointer, WHITE)


def make_screen_fade(img):
    """Fundido de pantalla: the scene fading to black from left to right."""
    disp = scene_screen(img)
    paint(img, masked_alpha(disp, hgrad(70, 200)), (0, 0, 0))


# ---- Audio ---------------------------------------------------------------------------------

def make_play_sfx(img):
    """Reproducir sonido SFX: a speaker blasting sound waves."""
    speaker(img, 14, 128, 1.0)
    for r, painter in ((48, CYAN), (90, GOLD)):
        part(img, stroke(arc_points(122, 128, r, -50, 50, 24), 20), painter, THIN + 1)


def make_play_sfx_file(img):
    """Reproducir sonido (archivo): a sound file page with the play button."""
    page = P([(30, 14), (150, 14), (200, 64), (200, 238), (30, 238)])
    part(img, page, WHITE)
    paint(img, P([(150, 14), (150, 64), (200, 64)]), (190, 200, 215))
    paint(img, stroke([(150, 14), (150, 64), (200, 64)], 6), BLACK)
    wave = [(52 + i * 4, 120 + 30 * math.sin(i * 0.55) * (1 - abs(i - 15) / 18)) for i in range(31)]
    paint(img, stroke(wave, 12), (40, 90, 235))
    play_disk(img)


def make_music_volume(img):
    """Volumen de musica: a music note above a volume slider."""
    note(img, 76, 138, 1.0, GOLD)
    eighth_note(img, (176, 112), 194, 22, PINK, rx=30, ry=22, flag=False)
    slider(img, 204, 22, 234, 150)


def make_sfx_volume(img):
    """Volumen de SFX: a speaker above a volume slider."""
    speaker(img, 40, 92, 0.78)
    for r in (36, 66):
        part(img, stroke(arc_points(128, 92, r, -50, 50, 20), 15), CYAN, THIN)
    slider(img, 212, 22, 234, 120)


def make_music_pitch(img):
    """Pitch de musica: a music note with up and down pitch arrows."""
    note(img, 72, 178, 1.15, PURPLE)
    part(img, arrow([(196, 118), (196, 50)], 22, 28, 30), GREEN, THIN + 1)
    part(img, arrow([(196, 142), (196, 210)], 22, 28, 30), RED, THIN + 1)


def make_reset_mix(img):
    """Restaurar mezcla: mixer faders with the reset badge."""
    part(img, R(14, 14, 214, 226, 20), DARK)
    for x, knob in ((56, 80), (114, 160), (172, 110)):
        paint(img, R(x - 7, 36, x + 7, 204, 7), BLACK)
        part(img, R(x - 26, knob - 15, x + 26, knob + 15, 8), GOLD, THIN)
        paint(img, R(x - 18, knob - 3, x + 18, knob + 3, 2), (120, 60, 0))
    badge_reset(img)


def make_fade_music(img):
    """Fundir volumen de musica: a music note beside a volume ramp sloping down."""
    note(img, 64, 150, 1.0, GOLD)
    wedge = P([(136, 40), (242, 196), (242, 230), (136, 230)])
    part(img, wedge, CYAN, THIN + 2)
    paint(img, I(wedge, P([(142, 60), (236, 198), (236, 212), (148, 84)])), (255, 255, 255), 0.5)


ICONS = {
    "ui.notify": make_notify,
    "ui.banner": make_banner,
    "ui.hud_text": make_hud_text,
    "ui.hud_bar": make_hud_bar,
    "ui.hud_animate": make_hud_animate,
    "ui.hud_remove": make_hud_remove,
    "ui.menu_button": make_menu_button,
    "ui.hud_opacity": make_hud_opacity,
    "ui.alert": make_alert,
    "visual.screen_tint": make_screen_tint,
    "visual.flash": make_flash,
    "visual.camera_shake": make_camera_shake,
    "visual.camera_zoom": make_camera_zoom,
    "visual.shader_fx": make_shader_fx,
    "visual.particles": make_particles,
    "visual.rainbow_hud": make_rainbow_hud,
    "visual.clear_fx": make_clear_fx,
    "audio.play_sfx": make_play_sfx,
    "audio.music_volume": make_music_volume,
    "audio.sfx_volume": make_sfx_volume,
    "audio.music_pitch": make_music_pitch,
    "audio.reset_mix": make_reset_mix,
    "ui.floating_text": make_floating_text,
    "ui.progress_toast": make_progress_toast,
    "ui.clear_huds": make_clear_huds,
    "visual.vignette_pulse": make_vignette_pulse,
    "visual.chromatic_burst": make_chromatic_burst,
    "visual.confetti_at": make_confetti_at,
    "ui.ask": make_ask,
    "ui.caption": make_caption,
    "ui.countdown": make_countdown,
    "ui.typewriter": make_typewriter,
    "visual.letterbox": make_letterbox,
    "visual.mouse_trail": make_mouse_trail,
    "visual.screen_fade": make_screen_fade,
    "audio.play_sfx_file": make_play_sfx_file,
    "audio.fade_music": make_fade_music,
}
