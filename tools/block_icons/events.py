"""Event (hat) block icons. See common.py for the shared vocabulary."""
from PIL import Image, ImageDraw

from common import *  # noqa: F401,F403


# ---- icons ---------------------------------------------------------------------------------

def make_mod_loaded(img):
    """Al cargar el mod: a puzzle piece (a mod) with a spark."""
    piece = D(U(R(26, 78, 182, 234, 18), C(104, 70, 34), C(184, 156, 34)), C(26, 156, 28))
    part(img, piece, GREEN)
    part(img, four_star(208, 50, 44), GOLD, THIN + 2)


def make_interval(img):
    """Cada X segundos: a clock inside a repeat arrow."""
    pts = arc_points(128, 128, 100, -70, 230)
    part(img, arrow(pts, 24, 28, 30), CYAN)
    part(img, C(128, 128, 64), WHITE)
    hands = U(stroke([(128, 128), (128, 86)], 13), stroke([(128, 128), (160, 140)], 13))
    paint(img, hands, (40, 44, 56))
    paint(img, C(128, 128, 10), (225, 35, 35))


def make_custom_signal(img):
    """Al recibir senal: a broadcast antenna."""
    mast = P([(128, 100), (88, 240), (168, 240)])
    part(img, mast, SILVER)
    paint(img, I(U(stroke([(112, 160), (144, 160)], 7), stroke([(102, 200), (154, 200)], 7)),
                 erode(mast, 2 * S)), (90, 100, 120))
    waves(img, 128, 92, (52, 90), ((-42, 42), (138, 222)), PINK)
    part(img, C(128, 92, 24), PINK, THIN + 2)


def make_menu_opened(img):
    """Al abrir Menu Principal: a house."""
    part(img, R(170, 34, 202, 100, 4), RED)
    part(img, R(44, 112, 212, 236, 8), WHITE)
    part(img, P([(128, 18), (244, 124), (12, 124)]), RED)
    part(img, R(106, 158, 150, 236, 8), WOOD, THIN + 1)
    part(img, C(140, 200, 5), GOLD, 3)


def make_creator_opened(img):
    """Al abrir CreatorLayer: a hammer."""
    u = (K, -K)
    o = (40, 224)
    part(img, axis_poly(o, u, [(0, -17), (176, -17), (176, 17), (0, 17)]), WOOD)
    head = axis_poly(o, u, [(140, -74), (204, -74), (204, 62), (140, 62)])
    part(img, head, SILVER)
    band = axis_poly(o, u, [(140, -10), (204, -10), (204, 10), (140, 10)])
    paint(img, I(band, erode(head, 2 * S)), (90, 100, 120), 0.6)


def make_garage_opened(img):
    """Al abrir Garage: the default GD cube."""
    cube(img, 22, 22, 234, 234, GREEN, RIM)


def make_search_opened(img):
    """Al abrir Buscador: a magnifying glass."""
    handle = axis_poly((150, 150), (K, K), [(0, -20), (100, -20), (100, 20), (0, 20)])
    part(img, U(handle, C(150 + 100 * K, 150 + 100 * K, 20)), GOLD)
    part(img, C(104, 104, 82), SILVER)
    lens = C(104, 104, 58)
    paint(img, dilate(lens, 5 * S), BLACK)
    fill(img, lens, (120, 240, 255), (0, 140, 230))
    paint(img, oval(84, 82, 22, 12, -40), (255, 255, 255), 0.85)


def make_editor_opened(img):
    """Al abrir Editor de Niveles: a level block being drawn."""
    block = R(18, 96, 168, 238, 12)
    part(img, block, BLUE)
    inner = D(R(40, 118, 146, 216, 6), R(52, 130, 134, 204, 4))
    paint(img, inner, (255, 255, 255), 0.8)
    pencil(img, (138, 150), (K, -K), 136, 22)


def make_play_started(img):
    """Al empezar un nivel: the green play button."""
    part(img, C(128, 128, 112), GREEN)
    part(img, P([(96, 66), (96, 190), (196, 128)]), WHITE, THIN + 2)


def make_play_frame(img):
    """Cada tick del nivel: a film frame with the player inside the level."""
    screen = film(img)
    ground = I(screen, R(0, 166, 256, 256))
    fill(img, ground, (24, 56, 160), (10, 30, 110))
    paint(img, I(screen, R(0, 164, 256, 169)), (255, 255, 255), 0.9)
    for y in (106, 126, 146):
        paint(img, R(46, y - 4, 92, y + 4, 4), (255, 255, 255), 0.7)
    cube(img, 106, 104, 166, 164)


def make_player_jump(img):
    """Al saltar: the cube over its jump arc."""
    part(img, R(14, 214, 242, 236, 8), WHITE, THIN)
    part(img, arrow(arc_points(128, 214, 98, 192, 334, 32), 18, 22, 24), CYAN, THIN + 1)
    cube(img, 92, 34, 164, 106)


def make_player_died(img):
    """Cuando el jugador muere: a skull."""
    skull = U(C(128, 106, 92), R(74, 140, 182, 226, 22))
    part(img, skull, WHITE)
    for x0 in (68, 136):
        eye = E(x0, 88, x0 + 52, 142)
        paint(img, eye, (40, 40, 50))
    paint(img, P([(128, 148), (114, 172), (142, 172)]), (40, 40, 50))
    for x in (104, 128, 152):
        paint(img, R(x - 4, 190, x + 4, 226, 3), (40, 40, 50))


def make_new_best(img):
    """Al superar tu record: a trophy."""
    for cx in (56, 200):
        part(img, D(C(cx, 74, 38), C(cx, 74, 20)), GOLD, THIN + 2)
    bowl = U(I(E(48, -70, 208, 166), R(48, 24, 208, 166)), R(48, 18, 208, 40, 6))
    stem = R(110, 150, 146, 196)
    base = R(66, 190, 190, 236, 10)
    part(img, U(bowl, stem, base), GOLD)
    star = P(star_points(128, 82, 40, 17))
    paint(img, dilate(star, 5 * S), BLACK)
    fill(img, star, WHITE_TOP, WHITE_BOTTOM)


def make_mode_changed(img):
    """Al cambiar de gamemode: the player going through a portal."""
    part(img, arrow([(20, 128), (196, 128)], 28, 32, 36), WHITE)
    ring = D(E(118, 12, 196, 244), E(138, 40, 176, 216))
    part(img, ring, PINK)
    shine = D(E(126, 22, 188, 234), E(130, 26, 184, 230))
    paint(img, I(shine, ring), (255, 255, 255), 0.5)


def make_level_completed(img):
    """Al completar el nivel: a checkered finish flag."""
    part(img, R(30, 30, 52, 242, 8), SILVER)
    part(img, C(41, 26, 17), GOLD, THIN)
    flag = R(52, 40, 232, 152, 6)
    part(img, flag, WHITE)
    cell = 30
    checks = Image.new("L", flag.size, 0)
    d = ImageDraw.Draw(checks)
    for row in range(4):
        for col in range(6):
            if (row + col) % 2 == 0:
                x, y = 52 + col * cell, 40 + row * cell
                d.rectangle((x * S, y * S, (x + cell) * S, (y + cell) * S), fill=255)
    fill(img, I(flag, checks), (70, 70, 84), (20, 20, 28))


def make_level_exit(img):
    """Al salir del nivel: a door with an exit arrow."""
    part(img, R(22, 18, 152, 238, 10), DARK)
    door = R(36, 32, 138, 238, 6)
    fill(img, door, (255, 232, 186), (196, 140, 80))
    paint(img, D(R(52, 50, 122, 126, 4), R(58, 56, 116, 120, 3)), (120, 76, 30), 0.7)
    part(img, C(120, 140, 9), GOLD, 4)
    part(img, arrow([(118, 176), (204, 176)], 30, 34, 36), GREEN)


def make_percent_reached(img):
    """Al alcanzar porcentaje: a percent sign over a progress bar."""
    mark = glyph("%", 150, (128, 84))
    paint(img, dilate(mark, RIM * S), BLACK)
    GOLD(img, mark)
    part(img, R(14, 176, 242, 238, 30), DARK)
    GREEN(img, R(26, 188, 152, 226, 18))


def make_pause_opened(img):
    """Al pausar el nivel: the pause button."""
    part(img, C(128, 128, 112), ORANGE)
    for x in (82, 140):
        part(img, R(x, 68, x + 36, 188, 8), WHITE, THIN + 2)


def make_level_info_opened(img):
    """Al abrir Info de nivel: a level card with an info badge."""
    part(img, R(14, 22, 206, 214, 18), WHITE)
    star = P(star_points(64, 72, 34, 15))
    part(img, star, GOLD, THIN)
    for box in ((110, 52, 184, 66), (110, 78, 168, 92), (36, 124, 184, 138), (36, 154, 150, 168)):
        paint(img, R(*box, 7), ROW)
    part(img, C(194, 194, 52), BLUE)
    mark = glyph("i", 78, (194, 194))
    paint(img, dilate(mark, 4 * S), BLACK)
    fill(img, mark, WHITE_TOP, WHITE_BOTTOM)


def make_profile_opened(img):
    """Al abrir un Perfil: a player."""
    person(img, 128, 16, 54, 206, 112, CYAN)


def make_button_clicked(img):
    """Al pulsar boton / asset: a pointer clicking a button."""
    part(img, R(14, 24, 222, 138, 34), GREEN)
    for a in (200, 235, 270):
        r = math.radians(a)
        ray = stroke([(128 + 30 * math.cos(r), 104 + 30 * math.sin(r)),
                      (128 + 54 * math.cos(r), 104 + 54 * math.sin(r))], 11)
        part(img, ray, WHITE, THIN)
    pointer = P([(132, 102), (132, 232), (162, 204), (184, 246), (208, 236), (188, 194), (230, 194)])
    part(img, pointer, WHITE)


def make_key_pressed(img):
    """Al pulsar atajo de tecla: a keycap."""
    part(img, R(18, 22, 238, 236, 34), (lambda im, m: fill(im, m, (205, 215, 225), (140, 150, 168))))
    top = R(38, 34, 218, 192, 26)
    fill(img, top, WHITE_TOP, (220, 232, 240))
    mark = glyph("F", 130, (128, 114))
    paint(img, mark, (52, 58, 78))


def make_beat_pulse(img):
    """En cada golpe de Beat: a note pulsing to the beat."""
    waves(img, 128, 130, (100,), ((-38, 38), (142, 218)), CYAN, 17)
    eighth_note(img, (112, 184), 132, 36, PINK, rx=40, ry=30)


def make_setting_changed(img):
    """Al cambiar un ajuste: a gear with a change arrow."""
    part(img, gear_mask(108, 108, 96, 72), SILVER)
    hole = C(108, 108, 30)
    paint(img, dilate(hole, 6 * S), BLACK)
    fill(img, hole, (130, 140, 160), (70, 78, 95))
    part(img, C(194, 194, 54), DARK, THIN)
    part(img, arrow(arc_points(194, 194, 32, -60, 220, 24), 14, 16, 18), GREEN, THIN)


def make_scene_changed(img):
    """Al cambiar de pantalla: one screen giving way to another."""
    window(img, (14, 14, 156, 134), CYAN)
    window(img, (100, 118, 242, 238), GOLD)
    part(img, arrow(arc_points(100, 150, 70, 160, 92, 20), 20, 24, 26), GREEN, THIN + 1)


def make_global_frame(img):
    """Cada frame (menus y nivel): a film frame showing the whole game."""
    film(img)
    globe(img, 128, 128, 54)


def make_timeout(img):
    """Tras X segundos (una vez): an hourglass."""
    glass = P([(62, 40), (194, 40), (140, 128), (194, 216), (62, 216), (116, 128)])
    paint(img, dilate(glass, RIM * S), BLACK)
    fill(img, glass, (225, 248, 255), (150, 215, 240))
    sand = U(I(glass, P([(92, 86), (164, 86), (128, 126)])), I(glass, P([(128, 150), (182, 216), (74, 216)])))
    GOLD(img, sand)
    paint(img, stroke([(128, 124), (128, 186)], 6), (255, 200, 40))
    for y in (14, 212):
        part(img, R(40, y, 216, y + 30, 10), WOOD)


def make_practice_toggled(img):
    """Al activar/quitar Practica: the practice checkpoint diamond."""
    gem = P([(128, 14), (226, 128), (128, 242), (30, 128)])
    part(img, gem, GREEN)
    inner = P([(128, 66), (180, 128), (128, 190), (76, 128)])
    paint(img, dilate(inner, 5 * S), BLACK)
    fill(img, inner, (230, 255, 180), (120, 220, 60))


def make_attempt_started(img):
    """Al empezar cada intento: the restart arrow around the cube."""
    pts = arc_points(128, 128, 94, -60, 222)
    part(img, arrow(pts, 28, 30, 34), GREEN)
    cube(img, 92, 92, 164, 164)


def make_thumbnail_loaded(img):
    """Al mostrarse una miniatura: a thumbnail picture."""
    part(img, R(14, 30, 242, 226, 20), WHITE)
    pic = R(32, 48, 224, 208, 10)
    paint(img, dilate(pic, 5 * S), BLACK)
    scene_in(img, pic)


def make_music_track_changed(img):
    """Al cambiar cancion del menu: a note and the skip button."""
    eighth_note(img, (70, 190), 88, 34, GOLD, rx=38, ry=28)
    skip = U(P([(150, 92), (150, 184), (206, 138)]), R(206, 92, 230, 184, 4))
    part(img, skip, WHITE, THIN + 2)


def make_global_signal(img):
    """Al recibir senal global: a globe broadcasting."""
    waves(img, 128, 152, (86, 118), ((218, 322),), PINK)
    globe(img, 128, 152, 64)


ICONS = {
    "event.mod_loaded": make_mod_loaded,
    "event.interval": make_interval,
    "event.custom_signal": make_custom_signal,
    "event.menu_opened": make_menu_opened,
    "event.creator_opened": make_creator_opened,
    "event.garage_opened": make_garage_opened,
    "event.search_opened": make_search_opened,
    "event.editor_opened": make_editor_opened,
    "event.play_started": make_play_started,
    "event.play_frame": make_play_frame,
    "event.player_jump": make_player_jump,
    "event.player_died": make_player_died,
    "event.new_best": make_new_best,
    "event.mode_changed": make_mode_changed,
    "event.level_completed": make_level_completed,
    "event.level_exit": make_level_exit,
    "event.percent_reached": make_percent_reached,
    "event.pause_opened": make_pause_opened,
    "event.level_info_opened": make_level_info_opened,
    "event.profile_opened": make_profile_opened,
    "event.button_clicked": make_button_clicked,
    "event.key_pressed": make_key_pressed,
    "event.beat_pulse": make_beat_pulse,
    "event.setting_changed": make_setting_changed,
    "event.scene_changed": make_scene_changed,
    "event.global_frame": make_global_frame,
    "event.timeout": make_timeout,
    "event.practice_toggled": make_practice_toggled,
    "event.attempt_started": make_attempt_started,
    "event.thumbnail_loaded": make_thumbnail_loaded,
    "event.music_track_changed": make_music_track_changed,
    "event.global_signal": make_global_signal,
}
