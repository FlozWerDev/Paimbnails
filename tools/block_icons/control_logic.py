"""Control, Logic and Settings-palette (special.*) block icons. See common.py for the vocabulary."""
from common import *  # noqa: F401,F403
from common import _draw


# ---- local helpers -------------------------------------------------------------------------

def _loop(img, painter=CYAN):
    """Circular repeat arrow around the center (the 'loop' motif of this module)."""
    part(img, arrow(arc_points(128, 128, 94, -60, 222), 28, 30, 34), painter)


def _stopwatch(img, cx=128, cy=140, r=96):
    """Stopwatch: clock with a top crown and a side button."""
    part(img, R(cx - 20, cy - r - 30, cx + 20, cy - r + 6, 6), GOLD, THIN + 2)
    part(img, R(cx - 34, cy - r - 40, cx + 34, cy - r - 18, 8), GOLD, THIN + 2)
    side = axis_poly((cx, cy), (K, -K), [(r - 10, -14), (r + 24, -14), (r + 24, 14), (r - 10, 14)])
    part(img, side, GOLD, THIN + 2)
    clock(img, cx, cy, r, WHITE, ((0, 0.66), (60, 0.0)))


def _megaphone(img):
    """Pink megaphone shouting to the right, with sound waves."""
    part(img, R(74, 130, 106, 196, 10), DARK, THIN + 2)
    cone = P([(40, 80), (150, 30), (150, 190), (40, 140)])
    part(img, U(cone, R(16, 76, 56, 144, 12)), PINK)
    part(img, R(140, 22, 170, 198, 12), WHITE, THIN + 2)
    waves(img, 156, 110, (48, 78), ((-38, 38),), PINK, 17)


def _venn(img, regions, painter=GOLD):
    """Two-circle Venn diagram. regions: subset of {'a', 'b', 'ab'} that are filled."""
    a, b = C(96, 128, 80), C(160, 128, 80)
    both = U(a, b)
    paint(img, dilate(both, RIM * S), BLACK)
    fill(img, both, (250, 252, 255), (200, 210, 225))
    if len(regions) == 3:
        painter(img, both)          # one ramp for the whole union, no seams
    else:
        masks = {"a": D(a, b), "b": D(b, a), "ab": I(a, b)}
        for key in regions:
            painter(img, masks[key])
    for cx in (96, 160):
        ring = D(C(cx, 128, 83), C(cx, 128, 77))
        paint(img, I(ring, both), BLACK)


def _field(img, box):
    """White rounded UI input field."""
    part(img, R(*box, 24), WHITE)


# ---- control -------------------------------------------------------------------------------

def make_if(img):
    """Si / si no: a road fork, green 'then' branch and red 'else' branch."""
    part(img, arrow([(128, 150), (196, 78)], 32, 36, 40), RED)
    part(img, arrow([(128, 150), (60, 78)], 32, 36, 40), GREEN)
    part(img, R(110, 140, 146, 240, 14), WHITE)


def make_repeat(img):
    """Repetir N veces: the loop arrow around a number."""
    _loop(img)
    text_glyph(img, "3", 118, (128, 134), GOLD)


def make_while_bounded(img):
    """Mientras <cond>: the loop arrow around a question mark (the condition)."""
    _loop(img)
    text_glyph(img, "?", 118, (128, 134), GOLD)


def make_repeat_until(img):
    """Repetir hasta: the loop arrow around a green check (stops when true)."""
    _loop(img)
    part(img, stroke([(92, 130), (118, 158), (166, 100)], 30), GREEN, RIM - 2)


def make_for_range(img):
    """Contar con variable: the loop arrow around a variable crate 'i'."""
    _loop(img)
    box_var(img, (82, 82, 174, 174), ORANGE, "i")


def make_forever(img):
    """Por siempre: a thick infinity sign."""
    pts = []
    for i in range(97):
        t = i * math.tau / 96
        k = 1 + math.sin(t) ** 2
        pts.append((128 + 100 * math.cos(t) / k, 128 + 132 * math.sin(t) * math.cos(t) / k))
    part(img, stroke(pts, 36), CYAN)
    paint(img, stroke([(pts[i][0], pts[i][1] - 8) for i in range(60, 77)], 7), (255, 255, 255), 0.55)


def make_wait(img):
    """Esperar segundos: a stopwatch."""
    _stopwatch(img)


def make_wait_until(img):
    """Esperar hasta: a stopwatch with the question badge (waits for a condition)."""
    _stopwatch(img, 116, 132, 90)
    badge_question(img)


def make_wait_frame(img):
    """Esperar 1 frame: a film frame showing '1'."""
    film(img)
    text_glyph(img, "1", 120, (128, 130), GOLD)


def make_stop(img):
    """Detener este script: a red stop sign."""
    def octagon(r):
        return P([(128 + r * math.cos(math.radians(22.5 + i * 45)),
                   128 + r * math.sin(math.radians(22.5 + i * 45))) for i in range(8)])
    part(img, octagon(116), RED)
    paint(img, D(octagon(100), octagon(88)), (255, 255, 255))
    part(img, R(62, 108, 194, 148, 10), WHITE, THIN)


def make_broadcast(img):
    """Enviar senal: a megaphone shouting waves."""
    _megaphone(img)


def make_broadcast_global(img):
    """Enviar senal global: the megaphone with the globe badge."""
    _megaphone(img)
    badge_globe(img)


def make_cooldown_ready(img):
    """Cooldown listo?: a recharged cooldown dial with the check badge."""
    cx, cy, r = 116, 116, 100
    part(img, C(cx, cy, r), DARK)
    inner = C(cx, cy, r - 14)
    sweep = _draw(lambda d: d.pieslice(((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S),
                                       -90, 180, fill=255))
    fill(img, I(inner, sweep), (150, 245, 255), (0, 160, 230))
    paint(img, stroke([(cx, cy), (cx, cy - r + 16)], 9), (255, 255, 255))
    paint(img, stroke([(cx, cy), (cx - r + 16, cy)], 9), (255, 255, 255))
    paint(img, C(cx, cy, 14), (255, 255, 255))
    badge_check(img)


# ---- logic ---------------------------------------------------------------------------------

def make_compare(img):
    """Comparar: a tilted balance scale."""
    part(img, R(60, 206, 196, 238, 12), SILVER)
    part(img, R(114, 56, 142, 214, 8), SILVER)
    left, right = (60, 98), (196, 66)
    for (x, y) in (left, right):
        bowl = I(C(x, y + 56, 42), R(0, y + 56, 256, 256))
        strings = U(stroke([(x, y), (x - 38, y + 58)], 8), stroke([(x, y), (x + 38, y + 58)], 8))
        part(img, strings, DARK, 4)
        part(img, U(bowl, R(x - 42, y + 52, x + 42, y + 62, 4)), GOLD, THIN + 2)
    part(img, stroke([left, right], 22), WOOD, THIN + 2)
    part(img, C(128, 82, 18), GOLD, THIN)


def make_and(img):
    """A y B: Venn diagram with only the overlap filled."""
    _venn(img, ("ab",))


def make_or(img):
    """A o B: Venn diagram with both circles filled."""
    _venn(img, ("a", "b", "ab"))


def make_xor(img):
    """A xor B: Venn diagram with both sides filled but not the overlap."""
    _venn(img, ("a", "b"))


def make_not(img):
    """No A: Venn complement, everything filled except the circle A (grayed 'A')."""
    frame = R(16, 28, 240, 228, 34)
    hole = C(128, 128, 70)
    part(img, frame, GOLD)
    paint(img, dilate(hole, 6 * S), BLACK)
    fill(img, hole, (250, 252, 255), (200, 210, 225))
    ink_glyph(img, "A", 86, (128, 132), (150, 160, 178))


def make_between(img):
    """Entre min y max: a ball inside two walls on a bar, with the question badge."""
    part(img, R(20, 102, 236, 130, 14), DARK)
    part(img, R(18, 42, 58, 178, 14), BLUE)
    part(img, R(198, 42, 238, 178, 14), RED)
    part(img, C(128, 96, 40), GOLD)
    badge_question(img)


def make_ternary(img):
    """si cond entonces A si no B: a decision diamond choosing value A or value B."""
    part(img, stroke([(96, 128), (176, 66)], 14), WHITE, THIN)
    part(img, stroke([(96, 128), (176, 190)], 14), WHITE, THIN)
    part(img, P([(70, 66), (130, 128), (70, 190), (10, 128)]), GOLD)
    ink_glyph(img, "?", 72, (70, 130), (120, 60, 0))
    for y, painter, label in ((66, GREEN, "A"), (190, RED, "B")):
        part(img, R(150, y - 48, 240, y + 48, 26), painter)
        text_glyph(img, label, 70, (195, y + 2), WHITE, 5)


def make_chance(img):
    """Probabilidad %: a die with a percent sign."""
    dice(img, 98, 98, 80, WHITE, 5)
    text_glyph(img, "%", 120, (186, 188), GOLD)


def make_is_empty(img):
    """Esta vacio: an open, empty cardboard box with the question badge."""
    part(img, P([(54, 88), (22, 40), (60, 26), (92, 74)]), WOOD, THIN + 2)
    part(img, P([(202, 88), (234, 40), (196, 26), (164, 74)]), WOOD, THIN + 2)
    part(img, P([(54, 92), (202, 92), (172, 64), (84, 64)]),
         lambda im, m: fill(im, m, (70, 46, 24), (40, 26, 12)), THIN + 2)
    part(img, R(30, 92, 226, 228, 12), WOOD)
    paint(img, R(30, 92, 226, 102), (110, 70, 30), 0.7)
    badge_question(img)


def make_bool(img):
    """Verdadero / falso: a green check disk and a red X disk."""
    part(img, C(92, 92, 78), GREEN)
    part(img, stroke([(56, 94), (84, 122), (132, 66)], 26), WHITE, 5)
    part(img, C(174, 174, 66), RED)
    a = 28
    part(img, U(stroke([(174 - a, 174 - a), (174 + a, 174 + a)], 24),
                stroke([(174 + a, 174 - a), (174 - a, 174 + a)], 24)), WHITE, 5)


# ---- settings palette items ----------------------------------------------------------------

def make_slider(img):
    """Ajuste deslizador: a slider track with a knob."""
    part(img, R(14, 110, 242, 146, 18), DARK)
    paint(img, R(24, 120, 150, 136, 8), (120, 230, 80))
    for x in (40, 84, 128, 172, 216):
        part(img, R(x - 5, 170, x + 5, 196, 4), WHITE, 4)
    part(img, C(150, 128, 46), GOLD)


def make_number(img):
    """Ajuste numero: a number field with up/down spinner."""
    _field(img, (14, 54, 242, 202))
    ink_glyph(img, "42", 104, (94, 130))
    btn = I(R(14, 54, 242, 202, 24), R(170, 0, 256, 256))
    BLUE(img, btn)
    paint(img, R(166, 54, 172, 202), BLACK)
    paint(img, R(170, 125, 242, 131), BLACK)
    part(img, P([(206, 76), (228, 110), (184, 110)]), WHITE, 3)
    part(img, P([(206, 180), (228, 146), (184, 146)]), WHITE, 3)


def make_toggle(img):
    """Ajuste interruptor: an ON switch."""
    toggle(img, (14, 66, 242, 190), True)


def make_text(img):
    """Ajuste texto: a text field with 'Aa' and a cursor."""
    _field(img, (14, 54, 242, 202))
    ink_glyph(img, "Aa", 104, (106, 130))
    paint(img, R(192, 76, 206, 180, 4), (40, 120, 255))


def make_color(img):
    """Ajuste color: a color wheel with a picker ring."""
    swatch_wheel(img, 128, 128, 108)
    part(img, D(C(168, 74, 28), C(168, 74, 14)), WHITE, THIN)


def make_choice(img):
    """Ajuste eleccion: a dropdown with its option list."""
    _field(img, (14, 14, 242, 96))
    paint(img, R(36, 46, 130, 64, 9), ROW)
    btn = I(R(14, 14, 242, 96, 24), R(168, 0, 256, 256))
    BLUE(img, btn)
    paint(img, R(164, 14, 170, 96), BLACK)
    part(img, P([(184, 44), (226, 44), (205, 70)]), WHITE, 3)
    part(img, R(14, 110, 206, 242, 16), WHITE)
    for i, y in enumerate((122, 164, 206)):
        if i == 1:
            fill(img, R(24, y - 6, 196, y + 30, 10), (110, 170, 255), (40, 90, 235))
            paint(img, R(40, y + 6, 150, y + 18, 6), (255, 255, 255))
        else:
            paint(img, R(40, y + 6, 166 - i * 10, y + 18, 6), ROW)


def make_note(img):
    """Nota: a yellow sticky note with a folded corner and a pin."""
    sheet = D(R(22, 30, 234, 238, 14), P([(234, 170), (234, 260), (166, 260), (256, 260)]))
    sheet = D(sheet, P([(170, 238), (234, 174), (256, 174), (256, 256), (170, 256)]))
    part(img, sheet, YELLOW)
    part(img, P([(170, 238), (234, 174), (176, 180)]), solid((255, 230, 120), (230, 170, 20), (130, 80, 0)), THIN)
    for i, y in enumerate((88, 126, 164)):
        paint(img, R(48, y, 206 - i * 40, y + 16, 8), (170, 120, 20))
    part(img, C(128, 34, 20), RED, THIN + 2)


ICONS = {
    "control.if": make_if,
    "control.repeat": make_repeat,
    "control.while_bounded": make_while_bounded,
    "control.wait": make_wait,
    "control.broadcast": make_broadcast,
    "logic.compare": make_compare,
    "logic.and": make_and,
    "logic.or": make_or,
    "logic.not": make_not,
    "control.cooldown_ready": make_cooldown_ready,
    "control.forever": make_forever,
    "control.repeat_until": make_repeat_until,
    "control.for_range": make_for_range,
    "control.wait_until": make_wait_until,
    "control.wait_frame": make_wait_frame,
    "control.stop": make_stop,
    "control.broadcast_global": make_broadcast_global,
    "logic.xor": make_xor,
    "logic.between": make_between,
    "logic.ternary": make_ternary,
    "logic.chance": make_chance,
    "logic.is_empty": make_is_empty,
    "logic.bool": make_bool,
    "special.slider": make_slider,
    "special.number": make_number,
    "special.toggle": make_toggle,
    "special.text": make_text,
    "special.color": make_color,
    "special.choice": make_choice,
    "special.note": make_note,
}
