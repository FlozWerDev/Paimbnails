"""Data block icons (variables, lists, mod settings, saved data, globals). See common.py.

Motifs: variable = orange crate (box_var), list = teal rows (list_stack), saved data = blue
floppy disk, global = globe, mod setting = gear. The badge says what the block does; the detail
on the main object also changes so siblings stay apart at 24 px.
"""
from common import *  # noqa: F401,F403


# ---- local helpers -------------------------------------------------------------------------

CRATE = (20, 40, 202, 216)
CRATE_FRONT = (109, 154)        # center of the crate front (below the lid) for CRATE


def _row(img, x0, y, x1, h=40, painter=TEAL, bar=True, i=0):
    """One list row in the list_stack style (index dot + value bar)."""
    part(img, R(x0, y, x1, y + h, 12), painter, THIN + 1)
    if bar:
        paint(img, C(x0 + 22, y + h / 2, 7), (255, 255, 255), 0.85)
        paint(img, R(x0 + 40, y + h / 2 - 5, x1 - 20 - (i % 2) * 30, y + h / 2 + 5, 5),
              (255, 255, 255), 0.6)


def _rows(img, x0, x1, ys, h=40, special=None, painter=TEAL):
    """Rows at the given y values; special maps row index -> (painter, dx)."""
    special = special or {}
    for i, y in enumerate(ys):
        p, dx = special.get(i, (painter, 0))
        _row(img, x0 + dx, y, x1 + dx, h, p, True, i)


def _floppy(img, box=(20, 20, 208, 208), painter=BLUE):
    """Big floppy disk (saved data); returns the white label mask."""
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    body = D(R(x0, y0, x1, y1, w * 0.1), P([(x1 - w * 0.16, y0 - 2), (x1 + 2, y0 - 2), (x1 + 2, y0 + h * 0.16)]))
    part(img, body, painter)
    shutter = R(x0 + w * 0.24, y0 + 6, x1 - w * 0.26, y0 + h * 0.36, 8)
    part(img, I(shutter, body), SILVER, THIN)
    paint(img, R(x0 + w * 0.5, y0 + h * 0.08, x0 + w * 0.62, y0 + h * 0.3, 4), INK)
    label = R(x0 + w * 0.13, y0 + h * 0.5, x1 - w * 0.13, y1 - h * 0.06, 10)
    part(img, label, WHITE, THIN)
    return label


def _magnifier(img, cx, cy, r, handle=(-K, K)):
    hx, hy = handle
    grip = axis_poly((cx + hx * r, cy + hy * r), handle, [(0, -16), (62, -16), (62, 16), (0, 16)])
    part(img, grip, GOLD)
    part(img, C(cx, cy, r + 12), SILVER)
    lens = C(cx, cy, r)
    paint(img, dilate(lens, 4 * S), BLACK)
    fill(img, lens, (200, 250, 255), (90, 190, 240))
    paint(img, oval(cx - r * 0.3, cy - r * 0.35, r * 0.36, r * 0.2, -40), (255, 255, 255), 0.85)


def _value_tile(img, cx, cy, half, text="5", painter=WHITE):
    """Small white value tile with a dark digit (a value going in/out)."""
    part(img, R(cx - half, cy - half, cx + half, cy + half, half * 0.3), painter)
    ink_glyph(img, text, int(half * 1.5), (cx, cy + 2))


def _sigma(img, box, painter=GOLD):
    x0, y0, x1, y1 = box
    my = (y0 + y1) / 2
    pts = [(x1, y0 + 14), (x1, y0), (x0, y0), (x0 + (x1 - x0) * 0.55, my), (x0, y1), (x1, y1), (x1, y1 - 14)]
    part(img, stroke(pts, 28), painter)


# ---- variables -----------------------------------------------------------------------------

def make_set_var(img):
    """Set variable: crate marked with '=' and the pencil badge."""
    box_var(img, CRATE)
    text_glyph(img, "=", 120, (98, 152), WHITE, THIN)
    badge_pencil(img)


def make_inc_var(img):
    """Add to variable: crate marked '+1' with the plus badge."""
    box_var(img, CRATE)
    text_glyph(img, "+1", 92, (100, 152), LIME, THIN)
    badge_plus(img)


def make_toggle_var(img):
    """Toggle boolean variable: crate with a big on/off switch on its front."""
    box_var(img, (18, 22, 200, 190))
    toggle(img, (68, 150, 236, 230), on=True)


def make_get_var(img):
    """Get variable: a value tile rising out of the crate, eye badge."""
    part(img, arrow([(156, 100), (156, 54)], 24, 28, 28), GREEN, THIN + 1)
    _value_tile(img, 82, 62, 44)
    box_var(img, (18, 96, 200, 236))
    badge_eye(img)


def make_var_exists(img):
    """Variable exists: crate with a name tag 'x' and the check badge."""
    box_var(img, CRATE)
    text_glyph(img, "x", 120, (100, 142), WHITE, THIN)
    badge_check(img)


def make_delete_var(img):
    """Delete variable: cracked crate with the red x badge."""
    box_var(img, CRATE)
    crack = stroke([(70, 92), (92, 128), (72, 160), (100, 198), (88, 216)], 9)
    paint(img, I(crack, erode(R(*CRATE, 16), 2 * S)), BLACK)
    crack2 = stroke([(156, 40), (140, 70), (160, 92)], 8)
    paint(img, I(crack2, erode(R(*CRATE, 16), 2 * S)), BLACK)
    badge_x(img)


def make_global_set(img):
    """Set global variable: crate in front of a globe, pencil badge."""
    globe(img, 158, 96, 74)
    box_var(img, (18, 110, 162, 238))
    text_glyph(img, "=", 92, (84, 182), WHITE, THIN)
    badge_pencil(img)


def make_global_get(img):
    """Get global variable: globe with a value tile rising from the crate, eye badge."""
    globe(img, 158, 96, 74)
    _value_tile(img, 74, 64, 38)
    box_var(img, (18, 110, 162, 238))
    badge_eye(img)


# ---- lists ---------------------------------------------------------------------------------

YS4 = (22, 72, 122, 172)


def make_list_push(img):
    """Push to list: a new gold row appended at the bottom, plus badge."""
    _rows(img, 18, 196, YS4, special={3: (GOLD, 0)})
    badge_plus(img)


def make_list_get(img):
    """Get list item: one gold row pulled out to the right, eye badge."""
    _rows(img, 18, 180, YS4, special={1: (GOLD, 50)})
    badge_eye(img)


def make_list_len(img):
    """List length: rows beside a gold double arrow measuring them."""
    _rows(img, 18, 150, YS4)
    shaft = stroke([(198, 70), (198, 186)], 28)
    heads = U(arrow_head([(198, 128), (198, 186)], 32, 40), arrow_head([(198, 128), (198, 70)], 32, 40))
    part(img, U(shaft, heads), GOLD)


def make_list_clear(img):
    """Clear list: empty gray rows with the red x badge."""
    for y in YS4:
        part(img, R(18, y, 196, y + 40, 12), GRAY, THIN + 1)
        paint(img, R(30, y + 8, 184, y + 32, 9), (60, 64, 78), 0.45)
    badge_x(img)


def make_list_contains(img):
    """List contains value?: magnifier over the rows, question badge."""
    _rows(img, 18, 196, YS4)
    _magnifier(img, 128, 98, 48)
    badge_question(img)


def make_list_remove_at(img):
    """Remove item at index: one red row pulled out, x badge."""
    _rows(img, 18, 180, YS4, special={1: (RED, 50)})
    badge_x(img)


def make_list_set(img):
    """Set list item: one gold row in place being written, pencil badge."""
    _rows(img, 18, 196, YS4, special={1: (GOLD, 0)})
    pencil(img, (130, 122), (K, -K), 96, 18)
    badge_pencil(img)


def make_list_insert(img):
    """Insert into list: gold row squeezing into the middle from the left, plus badge."""
    ys = (16, 61, 106, 151, 196)
    for i, y in enumerate(ys):
        if i != 2:
            _row(img, 18, y, 196, 36, TEAL, True, i)
    _row(img, 60, ys[2], 238, 36, GOLD, True, 2)
    part(img, arrow([(26, ys[2] + 18), (42, ys[2] + 18)], 16, 18, 16), GREEN, THIN)
    badge_plus(img)


def make_list_index_of(img):
    """Index in list: rows with one big gold index number pointing at a row."""
    _rows(img, 70, 236, YS4)
    part(img, C(60, 92, 42), GOLD)
    ink_glyph(img, "2", 60, (60, 94), (90, 50, 0))


def make_list_join(img):
    """Join list into text: rows merged by an arrow into a text card."""
    _rows(img, 18, 140, (16, 54, 92), h=30)
    part(img, arrow([(170, 40), (200, 100)], 18, 22, 22), GREEN, THIN + 1)
    part(img, R(36, 140, 236, 236, 18), WHITE)
    ink_glyph(img, "abc", 72, (136, 184))


def make_list_from_text(img):
    """List from text: a text card split by an arrow into list rows."""
    part(img, R(18, 18, 176, 100, 16), WHITE)
    ink_glyph(img, "abc", 60, (97, 58))
    part(img, arrow([(40, 106), (40, 186)], 18, 22, 22), GREEN, THIN + 1)
    _rows(img, 80, 240, (122, 162, 202), h=32)


def make_list_sum(img):
    """List sum: rows with a big gold sigma."""
    _rows(img, 18, 150, YS4)
    _sigma(img, (142, 74, 216, 216))


def make_list_random(img):
    """Random item: rows with a dice."""
    _rows(img, 18, 196, YS4)
    dice(img, 176, 176, 58, WHITE, 5)


def make_list_shuffle(img):
    """Shuffle list: rows with two crossing arrows."""
    _rows(img, 18, 238, YS4, special={0: (GOLD, 0), 3: (PINK, 0)})
    part(img, arrow([(34, 186), (84, 186), (156, 54), (200, 54)], 24, 30, 30), WHITE)
    part(img, arrow([(34, 54), (84, 54), (156, 186), (200, 186)], 24, 30, 30), WHITE)


def make_list_sort(img):
    """Sort list: bars of increasing length (ordered) with a down arrow."""
    for i, y in enumerate(YS4):
        x1 = 76 + i * 36
        part(img, R(18, y, x1, y + 40, 12), TEAL, THIN + 1)
        paint(img, C(40, y + 20, 7), (255, 255, 255), 0.85)
    part(img, arrow([(208, 36), (208, 190)], 28, 30, 40), GOLD)


# ---- settings / persistent data ------------------------------------------------------------

def make_get_setting(img):
    """Get mod setting: a big silver gear with the eye badge."""
    part(img, gear_mask(114, 114, 94, 72), SILVER)
    hole = C(114, 114, 30)
    paint(img, dilate(hole, 6 * S), BLACK)
    fill(img, hole, (130, 140, 160), (70, 78, 95))
    badge_eye(img)


def make_save_persist(img):
    """Save persistent data: floppy with a down arrow into it, pencil badge."""
    _floppy(img)
    part(img, arrow([(94, 100), (94, 180)], 22, 28, 30), GREEN, THIN)
    badge_pencil(img)


def make_load_persist(img):
    """Load persistent data: floppy with an up arrow out of it, eye badge."""
    _floppy(img)
    part(img, arrow([(94, 196), (94, 108)], 22, 28, 30), GOLD, THIN)
    badge_eye(img)


def make_persist_has(img):
    """Saved data exists: floppy with written rows on its label, check badge."""
    lab = _floppy(img)
    for i, y in enumerate((124, 150, 174)):
        paint(img, I(R(52, y, 160 - i * 20, y + 12, 6), lab), ROW)
    badge_check(img)


def make_persist_delete(img):
    """Delete saved data: red floppy with a blank label, x badge."""
    _floppy(img, painter=RED)
    badge_x(img)


ICONS = {
    "data.set_var": make_set_var,
    "data.inc_var": make_inc_var,
    "data.toggle_var": make_toggle_var,
    "data.get_var": make_get_var,
    "data.list_push": make_list_push,
    "data.list_get": make_list_get,
    "data.list_len": make_list_len,
    "data.list_clear": make_list_clear,
    "data.get_setting": make_get_setting,
    "data.save_persist": make_save_persist,
    "data.load_persist": make_load_persist,
    "data.list_contains": make_list_contains,
    "data.list_remove_at": make_list_remove_at,
    "data.list_set": make_list_set,
    "data.list_insert": make_list_insert,
    "data.list_index_of": make_list_index_of,
    "data.list_join": make_list_join,
    "data.list_sum": make_list_sum,
    "data.list_random": make_list_random,
    "data.list_shuffle": make_list_shuffle,
    "data.list_sort": make_list_sort,
    "data.list_from_text": make_list_from_text,
    "data.var_exists": make_var_exists,
    "data.delete_var": make_delete_var,
    "data.persist_has": make_persist_has,
    "data.persist_delete": make_persist_delete,
    "data.global_set": make_global_set,
    "data.global_get": make_global_get,
}
