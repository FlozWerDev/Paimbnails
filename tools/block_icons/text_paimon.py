"""Text and Paimbnails block icons. See common.py for the shared vocabulary."""
from PIL import ImageChops, ImageFilter

from common import *  # noqa: F401,F403


# ---- local helpers -------------------------------------------------------------------------

PAPER = solid((255, 255, 255), (232, 238, 246), (130, 140, 160))
LETTER = (40, 44, 56)
HILITE = solid((255, 250, 170), (255, 205, 40), (160, 100, 0))
SCREEN_RAMP = ((70, 150, 255), (30, 70, 200))
TERM = solid((80, 90, 120), (34, 38, 56), BLACK)


def tile(img, box, text, painter=PAPER, size=None, ink=LETTER, rim=RIM, radius=18):
    """A letter card: rounded paper tile with dark letters (the 'text' motif)."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, radius), painter, rim)
    if text:
        size = size or int((y1 - y0) * 0.72)
        ink_glyph(img, text, size, ((x0 + x1) / 2, (y0 + y1) / 2 + 2), ink)


def tile_row(img, letters, x0, y0, w, h, gap=8, painters=None, size=None):
    """Row of single-letter tiles; returns the boxes."""
    boxes = []
    for i, ch in enumerate(letters):
        bx = x0 + i * (w + gap)
        box = (bx, y0, bx + w, y0 + h)
        p = painters[i] if painters else PAPER
        tile(img, box, ch, p, size=size, rim=THIN + 2, radius=14)
        boxes.append(box)
    return boxes


def heart(cx, cy, r):
    """Heart mask centred near (cx, cy), about 2r wide."""
    lobe = r * 0.56
    return U(C(cx - lobe, cy - r * 0.3, lobe), C(cx + lobe, cy - r * 0.3, lobe),
             P([(cx - r * 1.08, cy - r * 0.12), (cx + r * 1.08, cy - r * 0.12), (cx, cy + r * 0.98)]))


def picture(img, box=(14, 30, 242, 226)):
    """Paimbnails level thumbnail: white frame with the sky/hills scene; returns the scene mask."""
    x0, y0, x1, y1 = box
    part(img, R(x0, y0, x1, y1, 20), WHITE)
    pic = R(x0 + 16, y0 + 16, x1 - 16, y1 - 16, 10)
    paint(img, dilate(pic, 5 * S), BLACK)
    scene_in(img, pic)
    return pic


def blurred_scene(img, mask, radius=9):
    """Draw scene_in inside mask, blurred (Paiblur look)."""
    layer = canvas()
    fill(layer, mask, *SCREEN_RAMP)
    scene_in(layer, mask)
    layer = layer.filter(ImageFilter.GaussianBlur(radius * S))
    layer.putalpha(ImageChops.multiply(layer.getchannel("A"), mask))
    # re-fill alpha holes the blur opened at the edges
    base = canvas()
    fill(base, mask, (120, 220, 255), (60, 150, 220))
    base.alpha_composite(layer)
    img.alpha_composite(base)


def dots(img, cx, cy, gap=40, r=13, rgb=LETTER):
    for dx in (-gap, 0, gap):
        paint(img, C(cx + dx, cy, r), rgb)


def num_disk(img, text, cx=194, cy=194, r=46, painter=BLUE):
    """Number result in a corner disk (index, count)."""
    part(img, C(cx, cy, r), painter, THIN + 2)
    text_glyph(img, text, int(r * 1.35), (cx, cy + 2), WHITE, 4)


# ---- Text ----------------------------------------------------------------------------------

def make_concat(img):
    """Join text: tile A plus tile B."""
    tile(img, (12, 58, 104, 198), "A", size=100)
    tile(img, (152, 58, 244, 198), "B", size=100)
    text_glyph(img, "+", 96, (128, 126), GOLD, THIN + 2)


def make_join3(img):
    """Join 3 texts: three letter tiles snapped together in a row."""
    painters = (PAPER, HILITE, PAPER)
    for i, ch in enumerate("ABC"):
        x = 12 + i * 78
        tile(img, (x, 64, x + 76, 192), ch, painters[i], size=82, rim=THIN + 3, radius=14)


def make_contains(img):
    """Text contains: a magnifier finding a letter on a text card, with a question badge."""
    tile(img, (12, 30, 232, 130), "abc", size=82)
    handle = axis_poly((122, 152), (K, K), [(0, -14), (64, -14), (64, 14), (0, 14)])
    part(img, U(handle, C(122 + 64 * K, 152 + 64 * K, 14)), GOLD)
    part(img, C(100, 130, 52), SILVER)
    lens = C(100, 130, 36)
    paint(img, dilate(lens, 4 * S), BLACK)
    fill(img, lens, (190, 250, 255), (90, 200, 245))
    ink_glyph(img, "b", 54, (100, 128))
    badge_question(img)


def make_starts_with(img):
    """Text starts with: letter row with the first tile highlighted, question badge."""
    tile_row(img, "abc", 12, 44, 66, 92, 10, (HILITE, PAPER, PAPER), size=66)
    part(img, arrow([(45, 214), (45, 160)], 22, 26, 28), GREEN, THIN + 1)
    badge_question(img)


def make_ends_with(img):
    """Text ends with: letter row with the last tile highlighted, question badge."""
    tile_row(img, "abc", 12, 44, 66, 92, 10, (PAPER, PAPER, HILITE), size=66)
    part(img, arrow([(20, 186), (124, 186)], 22, 26, 28), GREEN, THIN + 1)
    badge_question(img)


def make_case(img):
    """Upper / lower case: a big gold 'A' and a white 'a'."""
    text_glyph(img, "A", 186, (90, 122), GOLD)
    text_glyph(img, "a", 140, (186, 150), WHITE)


def make_length(img):
    """Text length: a text card measured by a ruler."""
    tile(img, (14, 20, 242, 124), "abc", size=86)
    ruler = R(14, 150, 242, 222, 10)
    part(img, ruler, YELLOW)
    ticks = []
    for i in range(9):
        x = 34 + i * 23.5
        h = 34 if i % 2 == 0 else 20
        ticks.append(R(x - 3.5, 150, x + 3.5, 150 + h, 2))
    paint(img, I(U(*ticks), ruler), (120, 70, 0))


def make_replace(img):
    """Replace in text: tile 'a' becomes tile 'b' (arrow between)."""
    tile(img, (12, 22, 110, 132), "a", solid((250, 250, 252), (200, 206, 218), (110, 116, 130)), size=86,
         ink=(110, 116, 130))
    tile(img, (140, 118, 244, 236), "b", HILITE, size=92)
    part(img, arrow(arc_points(140, 110, 74, 190, 290, 24), 22, 26, 28), GREEN, THIN + 1)


def make_format_time(img):
    """Format time MM:SS: a digital clock reading 1:05."""
    part(img, R(14, 54, 242, 202, 24), DARK)
    disp = R(30, 70, 226, 186, 14)
    paint(img, dilate(disp, 4 * S), BLACK)
    fill(img, disp, (24, 40, 60), (8, 16, 28))
    mark = glyph("1:05", 98, (128, 130))
    fill(img, mark, (160, 255, 170), (40, 220, 90))


def make_split_get(img):
    """Split text & get item: a text card broken in two along a zigzag, with a get badge."""
    zig = [(118, 0), (140, 60), (114, 100), (140, 140), (114, 180), (136, 256)]
    lp = I(R(14, 34, 236, 168, 18), P([(x - 10, y) for x, y in [(0, 0)] + zig + [(0, 256)]]))
    rp = I(R(26, 66, 242, 196, 18), P([(x + 12, y) for x, y in zig + [(256, 256), (256, 0)]]))
    part(img, lp, PAPER)
    part(img, rp, HILITE)
    ink_glyph(img, "a", 86, (62, 100))
    ink_glyph(img, "b", 86, (194, 124))
    badge_eye(img, 60, 206, 40)


def make_pad_zero(img):
    """Zero-pad number: '007' with gray padding zeros and a gold 7."""
    text_glyph(img, "00", 116, (88, 128), SILVER)
    text_glyph(img, "7", 150, (200, 128), GOLD)


def make_substring(img):
    """Substring: a text card with the middle letters selected."""
    part(img, R(14, 52, 242, 204, 20), PAPER)
    sel = R(72, 66, 184, 190, 12)
    part(img, sel, HILITE, THIN + 1)
    ink_glyph(img, "a", 80, (44, 126), (150, 156, 170))
    ink_glyph(img, "bc", 82, (128, 126))
    ink_glyph(img, "d", 80, (213, 126), (150, 156, 170))


def make_trim(img):
    """Trim spaces: two arrows squeezing a text tile."""
    tile(img, (82, 62, 174, 194), "a", size=100)
    part(img, arrow([(24, 128), (64, 128)], 24, 28, 26), RED, THIN + 1)
    part(img, arrow([(232, 128), (192, 128)], 24, 28, 26), RED, THIN + 1)


def make_repeat(img):
    """Repeat text: three stacked copies of a text card, marked x3."""
    for i, o in enumerate((0, 24, 48)):
        box = (14 + o, 14 + o, 166 + o, 128 + o)
        tile(img, box, "ab" if i == 2 else None, size=74)
    text_glyph(img, "x3", 84, (192, 206), GOLD, THIN + 3)


def make_reverse(img):
    """Reverse text: a text card with a U-turn arrow above it."""
    tile(img, (12, 118, 244, 230), "abc", size=88)
    pts = arc_points(128, 100, 66, 0, -180, 32)
    part(img, arrow(pts, 22, 26, 28), GREEN, THIN + 1)


def make_index_of(img):
    """Index in text: a pointer on one letter and the resulting position number."""
    tile(img, (12, 70, 232, 162), "abc", size=78)
    part(img, P([(98, 14), (158, 14), (128, 64)]), RED, THIN + 2)
    num_disk(img, "2")


def make_to_number(img):
    """Text to number: a text tile '"5"' turning into a gold number 5."""
    tile(img, (14, 74, 112, 182), "\"5\"", size=56)
    part(img, arrow([(116, 128), (146, 128)], 20, 26, 22), GREEN, THIN + 1)
    text_glyph(img, "5", 160, (194, 130), GOLD)


def make_format_number(img):
    """Number with decimals: '3.50' with the decimals in cyan."""
    text_glyph(img, "3", 146, (56, 124), GOLD)
    text_glyph(img, ".", 146, (104, 124), WHITE)
    text_glyph(img, "50", 98, (178, 146), (lambda im, m: fill(im, m, *SKY)))


def make_char_at(img):
    """Letter at: the letter at one position of a row popped up as a big gold tile."""
    for x in (12, 95, 178):
        part(img, R(x, 180, x + 66, 238, 14), PAPER if x != 95 else HILITE, THIN + 2)
    tile(img, (60, 14, 196, 150), "b", HILITE, size=120)
    part(img, P([(106, 150), (150, 150), (128, 172)]), HILITE, THIN + 1)


def make_count(img):
    """Count occurrences: a letter tile and gold tally marks."""
    tile(img, (12, 70, 104, 186), "a", size=96)
    marks = U(*[R(130 + i * 28, 54, 146 + i * 28, 202, 8) for i in range(4)],
              stroke([(122, 172), (230, 84)], 16))
    part(img, marks, GOLD, THIN + 3)


def make_newline(img):
    """Line break: the return arrow over a text card."""
    part(img, R(12, 22, 214, 216, 18), PAPER)
    paint(img, R(36, 52, 186, 70, 9), ROW)
    paint(img, R(36, 168, 120, 186, 9), ROW)
    pts = [(206, 70), (206, 132), (86, 132)]
    part(img, arrow(pts, 26, 32, 32), GOLD, THIN + 2)


# ---- Paimbnails ----------------------------------------------------------------------------

def make_pet_react(img):
    """Paimon Pet reaction: Paimon jumping above her shadow, with motion lines and sparkles."""
    paint(img, E(70, 216, 186, 242), BLACK, 0.45)
    for x in (26, 230):
        part(img, R(x - 7, 120, x + 7, 196, 7), WHITE, THIN)
    paimon_face(img, 128, 98, 84)
    sparkle(img, 38, 50, 26, PINK)
    sparkle(img, 218, 62, 20, CYAN)


def make_pet_say(img):
    """Paimon Pet says: a big speech bubble with dots and Paimon below."""
    bubble(img, (60, 14, 244, 138), tail="left")
    dots(img, 152, 76, 42, 14)
    paimon_face(img, 64, 186, 58)


def make_pet_hide_speech(img):
    """Hide pet speech: a speech bubble with a delete badge."""
    bubble(img, (14, 22, 236, 158), tail="left")
    dots(img, 124, 90, 46, 15)
    badge_x(img)


def make_pet_reaction(img):
    """Full pet reaction: Paimon with an exclamation bubble and a music note."""
    paimon_face(img, 106, 150, 92)
    part(img, U(R(152, 14, 240, 92, 30), P([(170, 80), (148, 118), (204, 88)])), WHITE)
    text_glyph(img, "!", 66, (196, 53), RED, 4)
    eighth_note(img, (206, 214), 216, 130, PINK, rx=28, ry=21, flag=False)


def make_pet_affection(img):
    """Pet affection level: a heart half filled like a gauge."""
    h = heart(128, 126, 102)
    paint(img, dilate(h, RIM * S), BLACK)
    fill(img, h, (250, 250, 255), (210, 214, 228))
    level = I(h, R(0, 124, 256, 256))
    fill(img, level, (255, 140, 190), (215, 20, 110))
    paint(img, I(R(0, 118, 256, 126), h), BLACK)
    paint(img, oval(72, 72, 24, 14, -35), (255, 255, 255), 0.9)


def make_pet_enabled(img):
    """Pet enabled: an on toggle with Paimon as the knob, question badge."""
    part(img, R(14, 50, 238, 160, 55), GREEN)
    paimon_face(img, 182, 100, 56)
    badge_question(img)


def make_copy_clipboard(img):
    """Copy to clipboard: a clipboard with a written sheet."""
    part(img, R(30, 28, 226, 242, 18), BROWN)
    paper = R(48, 58, 208, 226, 8)
    paint(img, dilate(paper, 4 * S), BLACK)
    fill(img, paper, WHITE_TOP, WHITE_BOTTOM)
    for i, y in enumerate((96, 134, 172)):
        paint(img, R(68, y, 188 - (i % 2) * 36, y + 16, 8), ROW)
    part(img, R(84, 12, 172, 54, 12), SILVER, THIN + 2)
    paint(img, R(110, 22, 146, 32, 5), (70, 78, 95))


def make_open_hub_tab(img):
    """Open Paimon Hub tab: a panel with tabs, the active tab gold, and a go arrow."""
    tabs = [(14, 28, 82), (88, 18, 156), (162, 28, 230)]
    for i, (x0, y0, x1) in enumerate(tabs):
        if i != 1:
            part(img, R(x0, y0, x1, 80, 14), SILVER, THIN + 2)
    part(img, R(14, 64, 242, 232, 18), WHITE)
    part(img, U(R(88, 18, 156, 82, 14), R(88, 64, 156, 82)), GOLD, THIN + 2)
    paint(img, R(14, 74, 242, 80), (210, 150, 0))
    for i, y in enumerate((110, 144)):
        paint(img, R(38, y, 160 - i * 40, y + 14, 7), ROW)
    badge_arrow(img)


def make_log(img):
    """Log to mod console: a dark terminal with a green prompt."""
    part(img, R(12, 26, 244, 230, 20), TERM)
    paint(img, I(R(12, 26, 244, 230, 20), R(0, 0, 256, 60)), (255, 255, 255), 0.18)
    for i, x in enumerate((36, 60, 84)):
        paint(img, C(x, 44, 8), ((255, 90, 90), (255, 200, 50), (100, 220, 90))[i])
    prompt = stroke([(46, 96), (90, 132), (46, 168)], 20)
    fill(img, prompt, (170, 255, 170), (50, 220, 90))
    fill(img, R(110, 158, 196, 178, 8), (170, 255, 170), (50, 220, 90))


def make_blur_screen(img):
    """Blur screen (Paiblur): a frame showing the level scene blurred, with bokeh dots."""
    part(img, R(14, 30, 242, 226, 20), WHITE)
    pic = R(30, 46, 226, 210, 10)
    paint(img, dilate(pic, 5 * S), BLACK)
    blurred_scene(img, pic, 11)
    for cx, cy, r in ((78, 96, 30), (150, 150, 38), (186, 84, 20), (70, 176, 16)):
        paint(img, I(C(cx, cy, r), pic), (255, 255, 255), 0.55)


def make_blur_clear(img):
    """Remove blur: the blurred frame with a delete badge."""
    make_blur_screen(img)
    badge_x(img)


def make_show_thumbnail(img):
    """Show level thumbnail: the thumbnail picture with a show badge."""
    picture(img)
    badge_eye(img)


def make_has_thumbnail(img):
    """Level has thumbnail: the thumbnail picture with a question badge."""
    picture(img)
    badge_question(img)


def make_thumb_color(img):
    """Thumbnail color: the thumbnail picture and its two dominant color chips."""
    picture(img, (14, 14, 200, 174))
    part(img, R(110, 156, 178, 238, 14), solid((150, 255, 250), (0, 190, 240), (0, 70, 130)), THIN + 2)
    part(img, R(176, 136, 244, 218, 14), solid((200, 255, 150), (70, 200, 60), (10, 90, 10)), THIN + 2)


def make_music_control(img):
    """Menu music control: a player bar with previous, pause and next buttons."""
    part(img, R(14, 62, 242, 194, 36), DARK)
    prev = U(P([(84, 100), (84, 156), (44, 128)]), R(36, 100, 50, 156, 3))
    nxt = U(P([(172, 100), (172, 156), (212, 128)]), R(206, 100, 220, 156, 3))
    part(img, prev, WHITE, THIN + 1)
    part(img, nxt, WHITE, THIN + 1)
    part(img, C(128, 128, 38), GREEN, THIN + 2)
    paint(img, U(R(110, 108, 123, 148, 4), R(133, 108, 146, 148, 4)), (255, 255, 255))


def make_music_track(img):
    """Menu song: a music note in front of a record."""
    rec = C(150, 106, 92)
    part(img, rec, DARK)
    paint(img, I(D(C(150, 106, 74), C(150, 106, 66)), rec), (255, 255, 255), 0.18)
    paint(img, I(D(C(150, 106, 54), C(150, 106, 48)), rec), (255, 255, 255), 0.18)
    part(img, C(150, 106, 30), PINK, THIN + 1)
    paint(img, C(150, 106, 8), BLACK)
    eighth_note(img, (62, 202), 78, 60, GOLD, rx=44, ry=32)


def make_music_paused(img):
    """Menu music paused: a music note with a pause sign, question badge."""
    eighth_note(img, (66, 196), 82, 30, GOLD, rx=44, ry=32)
    for x in (148, 192):
        part(img, R(x, 26, x + 32, 130, 8), WHITE, THIN + 2)
    badge_question(img)


ICONS = {
    "text.concat": make_concat,
    "text.contains": make_contains,
    "text.case": make_case,
    "text.length": make_length,
    "text.replace": make_replace,
    "text.format_time": make_format_time,
    "paimon.pet_react": make_pet_react,
    "paimon.pet_say": make_pet_say,
    "paimon.copy_clipboard": make_copy_clipboard,
    "paimon.open_hub_tab": make_open_hub_tab,
    "paimon.log": make_log,
    "text.split_get": make_split_get,
    "text.pad_zero": make_pad_zero,
    "text.substring": make_substring,
    "text.starts_with": make_starts_with,
    "text.ends_with": make_ends_with,
    "text.trim": make_trim,
    "text.repeat": make_repeat,
    "text.reverse": make_reverse,
    "text.index_of": make_index_of,
    "text.to_number": make_to_number,
    "text.format_number": make_format_number,
    "text.char_at": make_char_at,
    "text.count": make_count,
    "text.join3": make_join3,
    "text.newline": make_newline,
    "paimon.blur_screen": make_blur_screen,
    "paimon.blur_clear": make_blur_clear,
    "paimon.show_thumbnail": make_show_thumbnail,
    "paimon.has_thumbnail": make_has_thumbnail,
    "paimon.thumb_color": make_thumb_color,
    "paimon.pet_hide_speech": make_pet_hide_speech,
    "paimon.pet_reaction": make_pet_reaction,
    "paimon.pet_affection": make_pet_affection,
    "paimon.pet_enabled": make_pet_enabled,
    "paimon.music_control": make_music_control,
    "paimon.music_track": make_music_track,
    "paimon.music_paused": make_music_paused,
}
