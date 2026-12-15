"""Generates custom Geometry Dash-style glossy vector icons for PaiDraw v2.

Produces 200x200 RGBA PNGs in resources/ using thick black outlines,
vertical gradients, glossy highlights, and soft drop shadows.

Run from the repo root: python3 tools/gen_paidraw_icons.py
"""
import math
import os
import cairo

SIZE = 200
OL = 7.0
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "resources")


def hexc(h, a=1.0):
    h = h.lstrip("#")
    return (int(h[0:2], 16) / 255.0, int(h[2:4], 16) / 255.0, int(h[4:6], 16) / 255.0, a)


def rrect(x, y, w, h, r):
    def fn(c):
        rr = min(r, w * 0.5, h * 0.5)
        c.new_sub_path()
        c.arc(x + w - rr, y + rr, rr, -math.pi / 2, 0)
        c.arc(x + w - rr, y + h - rr, rr, 0, math.pi / 2)
        c.arc(x + rr, y + h - rr, rr, math.pi / 2, math.pi)
        c.arc(x + rr, y + rr, rr, math.pi, 1.5 * math.pi)
        c.close_path()
    return fn


def poly(pts):
    def fn(c):
        c.move_to(*pts[0])
        for p in pts[1:]:
            c.line_to(*p)
        c.close_path()
    return fn


def circle(cx, cy, r):
    def fn(c):
        c.new_sub_path()
        c.arc(cx, cy, r, 0, math.tau)
        c.close_path()
    return fn


def ellipse(cx, cy, rx, ry, rot=0.0):
    def fn(c):
        c.save()
        c.translate(cx, cy)
        c.rotate(rot)
        c.scale(rx, ry)
        c.new_sub_path()
        c.arc(0, 0, 1, 0, math.tau)
        c.close_path()
        c.restore()
    return fn


def ring(cx, cy, r_outer, r_inner):
    def fn(c):
        c.new_sub_path()
        c.arc(cx, cy, r_outer, 0, math.tau)
        c.close_path()
        c.new_sub_path()
        c.arc_negative(cx, cy, r_inner, math.tau, 0)
        c.close_path()
    return fn


def rotated(fn, cx, cy, deg):
    def wrap(c):
        c.save()
        c.translate(cx, cy)
        c.rotate(math.radians(deg))
        c.translate(-cx, -cy)
        fn(c)
        c.restore()
    return wrap


def star4(cx, cy, r, inner=0.28):
    pts = []
    for i in range(8):
        a = -math.pi / 2 + i * math.pi / 4
        rr = r if i % 2 == 0 else r * inner
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))

    def fn(c):
        c.move_to(*pts[0])
        for i in range(0, 8, 2):
            p_in = pts[(i + 1) % 8]
            p_next = pts[(i + 2) % 8]
            c.curve_to(p_in[0], p_in[1], p_in[0], p_in[1], *p_next)
        c.close_path()
    return fn


def star5(cx, cy, r_outer, r_inner=0.45):
    pts = []
    for i in range(10):
        a = -math.pi / 2 + i * math.pi / 5
        rr = r_outer if i % 2 == 0 else r_outer * r_inner
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return poly(pts)


def vgrad(top, bottom, y0, y1):
    g = cairo.LinearGradient(0, y0, 0, y1)
    g.add_color_stop_rgba(0, *hexc(top))
    g.add_color_stop_rgba(1, *hexc(bottom))
    return g


def path_extents(c, fn):
    c.new_path()
    fn(c)
    ext = c.fill_extents()
    c.new_path()
    return ext


def outline(c, fn, width=OL):
    c.new_path()
    fn(c)
    c.set_source_rgba(0, 0, 0, 1)
    c.set_line_width(width * 2)
    c.set_line_join(cairo.LINE_JOIN_ROUND)
    c.set_line_cap(cairo.LINE_CAP_ROUND)
    c.stroke_preserve()
    c.fill()


def fill(c, fn, top, bottom=None):
    _, y0, _, y1 = path_extents(c, fn)
    c.new_path()
    fn(c)
    if bottom is None:
        c.set_source_rgba(*hexc(top))
    else:
        c.set_source(vgrad(top, bottom, y0, y1))
    c.fill()


def gloss(c, fn, alpha=0.45, frac=0.45):
    x0, y0, x1, y1 = path_extents(c, fn)
    c.save()
    c.new_path()
    fn(c)
    c.clip()
    h = max(1.0, (y1 - y0) * frac)
    g = cairo.LinearGradient(0, y0, 0, y0 + h)
    g.add_color_stop_rgba(0, 1, 1, 1, alpha)
    g.add_color_stop_rgba(1, 1, 1, 1, 0)
    c.set_source(g)
    c.rectangle(x0, y0, x1 - x0, h)
    c.fill()
    c.restore()


def part(c, fn, top, bottom=None, shine=0.0, width=OL):
    outline(c, fn, width)
    fill(c, fn, top, bottom)
    if shine > 0:
        gloss(c, fn, shine)


def shadow(c, fns, dx=4, dy=7, alpha=0.32):
    c.push_group()
    c.translate(dx, dy)
    for fn in fns:
        outline(c, fn)
    c.translate(-dx, -dy)
    c.pop_group_to_source()
    c.paint_with_alpha(alpha)


def new_canvas():
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, SIZE, SIZE)
    c = cairo.Context(surf)
    c.set_antialias(cairo.ANTIALIAS_BEST)
    return surf, c


def save(surf, name):
    os.makedirs(OUT, exist_ok=True)
    path = os.path.normpath(os.path.join(OUT, name))
    surf.write_to_png(path)
    print("wrote", path)


# --------------------------------------------------------------------------
# Brand Logo
# --------------------------------------------------------------------------

def icon_logo():
    surf, c = new_canvas()
    # Painter's palette bean shape
    def palette(c):
        c.move_to(102, 34)
        c.curve_to(156, 34, 178, 74, 172, 118)
        c.curve_to(166, 156, 134, 172, 104, 162)
        c.curve_to(86, 156, 82, 134, 68, 136)
        c.curve_to(46, 140, 26, 126, 26, 98)
        c.curve_to(26, 56, 58, 34, 102, 34)
        c.close_path()

    handle = rotated(rrect(114, 16, 18, 92, 8), 123, 62, 34)
    ferrule = rotated(rrect(108, 96, 22, 18, 4), 119, 105, 34)
    bristle = rotated(poly([(106, 114), (132, 114), (124, 144), (112, 144)]), 119, 128, 34)
    spark = star4(44, 42, 22, 0.25)

    shadow(c, [palette, handle, spark])
    part(c, palette, "#ffe09a", "#d99242", shine=0.38)

    # Thumb hole
    hole = circle(60, 110, 12)
    outline(c, hole, 4.5)
    fill(c, hole, "#182848", "#2d4c85")

    # Paint blobs
    blobs = [
        (72, 62, 12, "#ff5c7c", "#c81e45"),
        (106, 52, 12, "#ffe652", "#f59e0b"),
        (140, 68, 12, "#4df06e", "#16a34a"),
        (146, 104, 12, "#3be1ff", "#0284c7"),
        (124, 136, 12, "#c678ff", "#7e22ce"),
    ]
    for bx, by, br, top, bot in blobs:
        part(c, circle(bx, by, br), top, bot, shine=0.45, width=4.0)

    # Angled GD brush across palette
    part(c, handle, "#ff8b3d", "#c2410c", shine=0.35, width=5.5)
    part(c, ferrule, "#f1f5f9", "#94a3b8", shine=0.4, width=5.0)
    part(c, bristle, "#44e4ff", "#0ea5e9", shine=0.45, width=5.0)
    part(c, spark, "#fff9b0", "#fbbf24", shine=0.3, width=4.0)
    return surf


# --------------------------------------------------------------------------
# Drawing Tools
# --------------------------------------------------------------------------

def icon_pencil():
    surf, c = new_canvas()
    cx, cy, ang = 100, 100, 40
    body = rotated(rrect(82, 46, 36, 94, 4), cx, cy, ang)
    eraser = rotated(rrect(82, 22, 36, 22, 7), cx, cy, ang)
    band = rotated(rrect(81, 40, 38, 12, 2), cx, cy, ang)
    wood = rotated(poly([(82, 140), (118, 140), (100, 178)]), cx, cy, ang)
    tip = rotated(poly([(93, 163), (107, 163), (100, 178)]), cx, cy, ang)

    shadow(c, [eraser, body, wood])
    part(c, eraser, "#ff86b7", "#db2777", shine=0.45)
    part(c, band, "#f1f5f9", "#94a3b8", shine=0.4, width=5.5)
    part(c, body, "#ffe247", "#f59e0b", shine=0.42)
    # center stripe detail
    stripe = rotated(rrect(94, 52, 12, 86, 2), cx, cy, ang)
    fill(c, stripe, "#fff59d", "#fbbf24")
    part(c, wood, "#fde6c4", "#d9a066", shine=0.25)
    part(c, tip, "#4b5563", "#111827", width=4.5)
    return surf


def icon_brush():
    surf, c = new_canvas()
    cx, cy, ang = 100, 100, 38
    handle = rotated(rrect(87, 18, 26, 86, 12), cx, cy, ang)
    ferrule = rotated(rrect(82, 96, 36, 20, 4), cx, cy, ang)
    def bristles_raw(c):
        c.move_to(82, 116)
        c.line_to(118, 116)
        c.curve_to(124, 146, 112, 168, 96, 180)
        c.curve_to(82, 164, 78, 140, 82, 116)
        c.close_path()
    bristles = rotated(bristles_raw, cx, cy, ang)

    shadow(c, [handle, ferrule, bristles])
    part(c, handle, "#38bdf8", "#0369a1", shine=0.45)
    part(c, ferrule, "#f8fafc", "#94a3b8", shine=0.4, width=6.0)
    part(c, bristles, "#7bf74c", "#16a34a", shine=0.5)
    return surf


def icon_marker():
    surf, c = new_canvas()
    cx, cy, ang = 100, 100, 38
    cap_end = rotated(rrect(80, 20, 40, 22, 6), cx, cy, ang)
    barrel = rotated(rrect(76, 38, 48, 86, 8), cx, cy, ang)
    neck = rotated(poly([(80, 124), (120, 124), (112, 144), (88, 144)]), cx, cy, ang)
    nib = rotated(poly([(88, 144), (112, 144), (112, 166), (88, 178)]), cx, cy, ang)

    shadow(c, [cap_end, barrel, neck, nib])
    part(c, cap_end, "#f472b6", "#be185d", shine=0.45)
    part(c, barrel, "#f8fafc", "#cbd5e1", shine=0.38)
    label = rotated(rrect(82, 56, 36, 52, 5), cx, cy, ang)
    part(c, label, "#f43f5e", "#be123c", shine=0.4, width=4.0)
    part(c, neck, "#475569", "#1e293b", shine=0.3, width=5.5)
    part(c, nib, "#fb7185", "#e11d48", shine=0.4, width=5.0)
    return surf


def icon_spray():
    surf, c = new_canvas()
    can = rrect(58, 66, 74, 106, 12)
    dome = ellipse(95, 68, 35, 16)
    nozzle = rrect(84, 34, 22, 24, 5)
    dot1 = circle(152, 44, 9)
    dot2 = circle(168, 62, 6)
    dot3 = circle(148, 68, 5)
    dot4 = circle(134, 48, 5)

    shadow(c, [can, dome, nozzle, dot1, dot2, dot3, dot4])
    part(c, nozzle, "#f8fafc", "#94a3b8", shine=0.4, width=5.5)
    part(c, dome, "#e2e8f0", "#94a3b8", shine=0.45, width=6.0)
    part(c, can, "#34d399", "#059669", shine=0.42)
    stripe = rrect(64, 96, 62, 48, 6)
    part(c, stripe, "#fef08a", "#eab308", shine=0.35, width=4.5)
    part(c, dot1, "#67e8f9", "#06b6d4", shine=0.45, width=4.5)
    part(c, dot2, "#67e8f9", "#06b6d4", shine=0.45, width=4.0)
    part(c, dot3, "#a5f3fc", "#22d3ee", shine=0.4, width=3.5)
    part(c, dot4, "#a5f3fc", "#22d3ee", shine=0.4, width=3.5)
    return surf


def icon_eraser():
    surf, c = new_canvas()
    cx, cy, ang = 100, 100, -32
    pink = rotated(rrect(44, 62, 72, 76, 10), cx, cy, ang)
    blue = rotated(rrect(104, 62, 54, 76, 10), cx, cy, ang)
    shadow(c, [pink, blue])
    part(c, pink, "#ff99c8", "#ec4899", shine=0.45)
    part(c, blue, "#60a5fa", "#2563eb", shine=0.45)
    return surf


def icon_fill():
    surf, c = new_canvas()
    cx, cy = 88, 102
    bucket = rotated(rrect(44, 58, 76, 84, 10), cx, cy, 35)
    rim = rotated(ellipse(82, 58, 40, 12), cx, cy, 35)
    def spill(c):
        c.move_to(120, 96)
        c.curve_to(152, 92, 166, 118, 162, 152)
        c.curve_to(160, 168, 146, 172, 140, 158)
        c.curve_to(136, 144, 134, 126, 118, 114)
        c.close_path()
    drop = circle(154, 172, 9)

    shadow(c, [bucket, rim, spill, drop])
    part(c, spill, "#38f3ff", "#0284c7", shine=0.45, width=5.5)
    part(c, drop, "#38f3ff", "#0284c7", shine=0.45, width=4.5)
    part(c, bucket, "#f1f5f9", "#64748b", shine=0.42)
    part(c, rim, "#cbd5e1", "#475569", shine=0.35, width=5.5)
    paint_pool = rotated(ellipse(82, 58, 28, 7), cx, cy, 35)
    fill(c, paint_pool, "#38f3ff", "#0ea5e9")
    return surf


def icon_line():
    surf, c = new_canvas()
    bar = rotated(rrect(26, 90, 148, 20, 9), 100, 100, -40)
    p1 = circle(46, 146, 18)
    p2 = circle(154, 54, 18)
    shadow(c, [bar, p1, p2])
    part(c, bar, "#7dd3fc", "#0284c7", shine=0.45)
    part(c, p1, "#fde047", "#f59e0b", shine=0.45, width=6.0)
    part(c, p2, "#fde047", "#f59e0b", shine=0.45, width=6.0)
    return surf


def icon_rect():
    surf, c = new_canvas()
    outer = rrect(34, 46, 132, 108, 16)
    inner = rrect(58, 70, 84, 60, 6)
    def frame(c):
        outer(c)
        c.new_sub_path()
        c.rectangle(142, 70, -84, 60)
        c.close_path()
    shadow(c, [outer])
    part(c, outer, "#38bdf8", "#1d4ed8", shine=0.45)
    outline(c, inner, 5.0)
    fill(c, inner, "#1e3a8a", "#0f172a")
    return surf


def icon_circle():
    surf, c = new_canvas()
    outer = circle(100, 100, 66)
    inner = circle(100, 100, 38)
    shadow(c, [outer])
    part(c, outer, "#7df74a", "#15803d", shine=0.45)
    outline(c, inner, 5.0)
    fill(c, inner, "#14532d", "#052e16")
    return surf


def icon_eyedropper():
    surf, c = new_canvas()
    cx, cy, ang = 100, 100, 42
    bulb = rotated(rrect(80, 20, 40, 48, 20), cx, cy, ang)
    collar = rotated(rrect(72, 62, 56, 16, 6), cx, cy, ang)
    tube = rotated(poly([(84, 78), (116, 78), (108, 154), (92, 154)]), cx, cy, ang)
    tip = rotated(poly([(93, 154), (107, 154), (100, 176)]), cx, cy, ang)
    liquid = rotated(poly([(88, 114), (112, 114), (107, 152), (93, 152)]), cx, cy, ang)

    shadow(c, [bulb, collar, tube, tip])
    part(c, tube, "#f1f5f9", "#cbd5e1", shine=0.45)
    fill(c, liquid, "#e879f9", "#9333ea")
    part(c, tip, "#e879f9", "#7e22ce", shine=0.4, width=4.5)
    part(c, collar, "#fef08a", "#d97706", shine=0.45, width=5.5)
    part(c, bulb, "#c084fc", "#6b21a8", shine=0.45)
    return surf


def icon_stamp():
    surf, c = new_canvas()
    knob = circle(100, 46, 22)
    neck = poly([(86, 64), (114, 64), (122, 102), (78, 102)])
    base = rrect(36, 102, 128, 36, 10)
    pad = rrect(48, 138, 104, 18, 5)
    spark = star4(152, 54, 18, 0.28)

    shadow(c, [knob, neck, base, pad, spark])
    part(c, neck, "#fca5a5", "#dc2626", shine=0.35)
    part(c, knob, "#fb7185", "#e11d48", shine=0.48)
    part(c, base, "#fcd34d", "#d97706", shine=0.45)
    part(c, pad, "#60a5fa", "#1d4ed8", shine=0.35, width=5.5)
    part(c, spark, "#fff59d", "#fbbf24", shine=0.3, width=4.0)
    return surf


# --------------------------------------------------------------------------
# Canvas Modifiers & Actions
# --------------------------------------------------------------------------

def icon_symmetry():
    surf, c = new_canvas()
    left_wing = poly([(82, 46), (28, 100), (82, 154)])
    right_wing = poly([(118, 46), (172, 100), (118, 154)])
    axis = rrect(93, 24, 14, 152, 7)

    shadow(c, [left_wing, right_wing, axis])
    part(c, left_wing, "#67e8f9", "#0284c7", shine=0.45)
    part(c, right_wing, "#f472b6", "#db2777", shine=0.45)
    part(c, axis, "#fef08a", "#f59e0b", shine=0.4, width=5.5)
    return surf


def icon_layers():
    surf, c = new_canvas()
    bot = poly([(100, 114), (168, 142), (100, 170), (32, 142)])
    mid = poly([(100, 74), (168, 102), (100, 130), (32, 102)])
    top = poly([(100, 34), (168, 62), (100, 90), (32, 62)])

    shadow(c, [bot, mid, top])
    part(c, bot, "#60a5fa", "#1d4ed8", shine=0.35)
    part(c, mid, "#4ade80", "#15803d", shine=0.35)
    part(c, top, "#fde047", "#f59e0b", shine=0.45)
    return surf


def icon_grid():
    surf, c = new_canvas()
    bars = [
        rrect(64, 28, 14, 144, 6),
        rrect(122, 28, 14, 144, 6),
        rrect(28, 64, 144, 14, 6),
        rrect(28, 122, 144, 14, 6),
    ]
    shadow(c, bars)
    for b in bars:
        part(c, b, "#e2e8f0", "#64748b", shine=0.4, width=5.5)
    return surf


def icon_undo(mirror=False):
    surf, c = new_canvas()
    def arrow_raw(c):
        # Curved arrow pointing left (or right if mirror)
        c.move_to(34, 88)
        c.line_to(84, 42)
        c.line_to(84, 70)
        c.curve_to(146, 70, 168, 104, 158, 152)
        c.curve_to(142, 124, 118, 110, 84, 110)
        c.line_to(84, 136)
        c.close_path()

    def fn(c):
        if mirror:
            c.save()
            c.translate(SIZE, 0)
            c.scale(-1, 1)
            arrow_raw(c)
            c.restore()
        else:
            arrow_raw(c)

    shadow(c, [fn])
    if mirror:
        part(c, fn, "#67e8f9", "#0284c7", shine=0.45)
    else:
        part(c, fn, "#fde047", "#ea580c", shine=0.45)
    return surf


def icon_clear():
    surf, c = new_canvas()
    lid_knob = rrect(82, 28, 36, 14, 6)
    lid = rrect(42, 42, 116, 20, 8)
    bin_body = poly([(54, 64), (146, 64), (136, 168), (64, 168)])

    shadow(c, [lid_knob, lid, bin_body])
    part(c, bin_body, "#fb7185", "#dc2626", shine=0.4)
    part(c, lid_knob, "#fda4af", "#e11d48", shine=0.4, width=5.5)
    part(c, lid, "#fda4af", "#e11d48", shine=0.45)
    for sx in (78, 100, 122):
        slat = rrect(sx - 5, 82, 10, 68, 5)
        part(c, slat, "#ffe4e6", "#9f1239", width=3.5)
    return surf


def icon_save():
    surf, c = new_canvas()
    disk = rrect(34, 34, 132, 132, 16)
    shutter = rrect(62, 34, 72, 48, 6)
    label = rrect(54, 104, 92, 54, 8)
    shadow(c, [disk])
    part(c, disk, "#7bf74c", "#15803d", shine=0.45)
    part(c, shutter, "#f8fafc", "#94a3b8", shine=0.4, width=5.0)
    part(c, label, "#fef9c3", "#facc15", shine=0.3, width=5.0)
    slot = rrect(108, 44, 14, 28, 4)
    fill(c, slot, "#334155", "#0f172a")
    return surf


# --------------------------------------------------------------------------
# Reactions
# --------------------------------------------------------------------------

def icon_react_fire():
    surf, c = new_canvas()
    def outer_flame(c):
        c.move_to(102, 22)
        c.curve_to(138, 60, 164, 88, 158, 130)
        c.curve_to(154, 162, 128, 178, 100, 178)
        c.curve_to(68, 178, 42, 158, 42, 122)
        c.curve_to(42, 92, 62, 74, 70, 56)
        c.curve_to(74, 74, 84, 78, 88, 66)
        c.curve_to(90, 52, 92, 36, 102, 22)
        c.close_path()

    def inner_flame(c):
        c.move_to(100, 88)
        c.curve_to(122, 110, 132, 128, 126, 148)
        c.curve_to(120, 166, 108, 172, 100, 172)
        c.curve_to(84, 172, 72, 156, 74, 134)
        c.curve_to(76, 116, 88, 102, 100, 88)
        c.close_path()

    shadow(c, [outer_flame])
    part(c, outer_flame, "#ff9933", "#dc2626", shine=0.4)
    part(c, inner_flame, "#fef08a", "#f59e0b", shine=0.4, width=4.5)
    return surf


def icon_react_star():
    surf, c = new_canvas()
    st = star5(100, 104, 72, 0.46)
    sp = star4(154, 48, 18, 0.26)
    shadow(c, [st, sp])
    part(c, st, "#fff066", "#f59e0b", shine=0.5)
    part(c, sp, "#ffffff", "#fde047", width=4.0)
    return surf


def icon_react_laugh():
    surf, c = new_canvas()
    face = circle(100, 100, 68)
    shadow(c, [face])
    part(c, face, "#ffe652", "#f59e0b", shine=0.48)

    # Laughing eyes (happy arcs)
    for ex, sign in [(74, 1), (126, -1)]:
        c.new_path()
        c.move_to(ex - 16, 86)
        c.curve_to(ex - 8, 70, ex + 8, 70, ex + 16, 86)
        c.set_source_rgba(0, 0, 0, 1)
        c.set_line_width(8)
        c.set_line_cap(cairo.LINE_CAP_ROUND)
        c.stroke()

    # Big open laughing mouth
    def mouth(c):
        c.move_to(60, 110)
        c.line_to(140, 110)
        c.curve_to(138, 154, 62, 154, 60, 110)
        c.close_path()
    part(c, mouth, "#7f1d1d", "#450a0a", width=4.5)

    # Tears of joy
    t1 = rotated(ellipse(42, 104, 12, 7), 42, 104, -30)
    t2 = rotated(ellipse(158, 104, 12, 7), 158, 104, 30)
    part(c, t1, "#67e8f9", "#0284c7", shine=0.4, width=4.0)
    part(c, t2, "#67e8f9", "#0284c7", shine=0.4, width=4.0)
    return surf


# --------------------------------------------------------------------------
# Mode Badges
# --------------------------------------------------------------------------

def icon_mode_classic():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#38bdf8", "#1d4ed8", shine=0.45)

    # Mini pencil + sparkle inside
    cx, cy, ang = 96, 104, 42
    body = rotated(rrect(84, 58, 24, 70, 4), cx, cy, ang)
    wood = rotated(poly([(84, 128), (108, 128), (96, 154)]), cx, cy, ang)
    part(c, body, "#fde047", "#f59e0b", shine=0.4, width=5.0)
    part(c, wood, "#fde6c4", "#d97706", width=4.5)
    part(c, star4(134, 62, 22, 0.28), "#ffffff", "#fde047", width=4.5)
    return surf


def icon_mode_speed():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#fb923c", "#dc2626", shine=0.45)

    bolt = poly([
        (114, 44), (66, 106), (98, 106),
        (82, 158), (138, 92), (104, 92),
    ])
    part(c, bolt, "#fef08a", "#facc15", shine=0.45, width=5.5)
    return surf


def icon_mode_freedraw():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#4ade80", "#15803d", shine=0.45)

    st = star5(100, 102, 48, 0.45)
    part(c, st, "#fff066", "#f59e0b", shine=0.45, width=5.5)
    part(c, circle(66, 66, 11), "#f472b6", "#db2777", width=4.0)
    part(c, circle(136, 134, 11), "#38bdf8", "#0284c7", width=4.0)
    return surf


def icon_mode_chain():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#c084fc", "#7e22ce", shine=0.45)

    l1 = rotated(ring(78, 114, 28, 14), 78, 114, -35)
    l2 = rotated(ring(122, 86, 28, 14), 122, 86, -35)
    part(c, l1, "#fde047", "#f59e0b", shine=0.4, width=5.0)
    part(c, l2, "#67e8f9", "#0284c7", shine=0.4, width=5.0)
    return surf


def icon_mode_anim():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#f472b6", "#be185d", shine=0.45)

    film = rrect(48, 54, 104, 92, 10)
    part(c, film, "#1e293b", "#0f172a", width=5.0)
    play = poly([(84, 76), (128, 100), (84, 124)])
    part(c, play, "#7bf74c", "#16a34a", shine=0.4, width=4.5)
    return surf


def icon_mode_blind():
    surf, c = new_canvas()
    badge = rrect(26, 26, 148, 148, 28)
    shadow(c, [badge])
    part(c, badge, "#334155", "#0f172a", shine=0.38)

    def eye(c):
        c.move_to(48, 100)
        c.curve_to(72, 66, 128, 66, 152, 100)
        c.curve_to(128, 134, 72, 134, 48, 100)
        c.close_path()
    part(c, eye, "#f8fafc", "#cbd5e1", width=5.0)
    part(c, circle(100, 100, 18), "#a855f7", "#581c87", width=4.5)
    slash = rotated(rrect(36, 94, 128, 12, 6), 100, 100, -35)
    part(c, slash, "#fb7185", "#e11d48", width=4.5)
    return surf


GENERATORS = [
    ("paim_draw_logo.png", icon_logo),
    ("paim_draw_pencil.png", icon_pencil),
    ("paim_draw_brush.png", icon_brush),
    ("paim_draw_marker.png", icon_marker),
    ("paim_draw_spray.png", icon_spray),
    ("paim_draw_eraser.png", icon_eraser),
    ("paim_draw_fill.png", icon_fill),
    ("paim_draw_line.png", icon_line),
    ("paim_draw_rect.png", icon_rect),
    ("paim_draw_circle.png", icon_circle),
    ("paim_draw_eyedropper.png", icon_eyedropper),
    ("paim_draw_stamp.png", icon_stamp),
    ("paim_draw_symmetry.png", icon_symmetry),
    ("paim_draw_layers.png", icon_layers),
    ("paim_draw_grid.png", icon_grid),
    ("paim_draw_undo.png", lambda: icon_undo(False)),
    ("paim_draw_redo.png", lambda: icon_undo(True)),
    ("paim_draw_clear.png", icon_clear),
    ("paim_draw_save.png", icon_save),
    ("paim_draw_react_fire.png", icon_react_fire),
    ("paim_draw_react_star.png", icon_react_star),
    ("paim_draw_react_laugh.png", icon_react_laugh),
    ("paim_draw_mode_classic.png", icon_mode_classic),
    ("paim_draw_mode_speed.png", icon_mode_speed),
    ("paim_draw_mode_freedraw.png", icon_mode_freedraw),
    ("paim_draw_mode_chain.png", icon_mode_chain),
    ("paim_draw_mode_anim.png", icon_mode_anim),
    ("paim_draw_mode_blind.png", icon_mode_blind),
]


def main():
    for filename, fn in GENERATORS:
        surf = fn()
        save(surf, filename)


if __name__ == "__main__":
    main()
