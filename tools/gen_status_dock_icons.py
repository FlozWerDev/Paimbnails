"""Generates the main menu status dock glyphs: resources/paim_dock_*.png.

Same flat GD look as the other paim_ui / paim_garage glyphs (black outline, vertical ramp,
bevel). The dock draws them between 10 and 18 points, so the files are 128 px (32 points at
UHD). The badge and glow are small helper sprites the dock tints and animates at runtime.

Run from the repo root: python tools/gen_status_dock_icons.py [--preview preview.png]
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(__file__))
from gen_gd_ui_icons import N, OUT, S, canvas, dilate, fill, paint, shape_mask  # noqa: E402
from gen_garage_icons import BLACK, CYAN, GREEN, bevel, solid, white_body  # noqa: E402

OUT_PX = 128
RIM = 12          # outline of main shapes, a bit thicker than hub icons: these render smaller
THIN = 7

GOLD = solid((255, 246, 92), (255, 148, 28), (176, 84, 0))
RED = solid((255, 120, 100), (225, 35, 35), (110, 0, 0))
SILVER = solid((240, 244, 250), (150, 160, 175), (40, 50, 70))
SCREEN = solid((90, 220, 255), (20, 90, 220), (0, 30, 100))
ORANGE = solid((255, 210, 110), (245, 130, 30), (120, 50, 0))

written = []


def sc(*pts):
    return [(x * S, y * S) for x, y in pts]


def box(x0, y0, x1, y1):
    return (x0 * S, y0 * S, x1 * S, y1 * S)


def outlined(img, mask, painter, rim=RIM, shadow=True):
    out = dilate(mask, rim * S)
    if shadow:
        paint(img, ImageChops.offset(out, 4 * S, 6 * S), BLACK, 0.30)
    paint(img, out, BLACK)
    painter(img, mask)


def finish(img, name, px=OUT_PX):
    img = img.resize((px, px), Image.LANCZOS)
    path = os.path.join(OUT, name)
    img.save(path)
    written.append((name, img))
    print("wrote", os.path.normpath(path))


def make_launch():
    """Control center: three slider tracks with knobs at different heights."""
    img = canvas()
    tracks = []
    for x in (64, 128, 192):
        tracks.append(shape_mask(lambda d, x=x: d.rounded_rectangle(box(x - 13, 30, x + 13, 226), 13 * S, fill=255)))
    all_tracks = tracks[0]
    for t in tracks[1:]:
        all_tracks = ImageChops.lighter(all_tracks, t)
    knobs = [(64, 160, GOLD), (128, 82, CYAN), (192, 136, GREEN)]
    knob_masks = [shape_mask(lambda d, x=x, y=y: d.ellipse(box(x - 34, y - 34, x + 34, y + 34), fill=255))
                  for x, y, _ in knobs]
    union = all_tracks
    for k in knob_masks:
        union = ImageChops.lighter(union, k)
    out = dilate(union, RIM * S)
    paint(img, ImageChops.offset(out, 4 * S, 6 * S), BLACK, 0.30)
    paint(img, out, BLACK)
    white_body(img, all_tracks)
    for (x, y, painter), k in zip(knobs, knob_masks):
        paint(img, dilate(k, THIN * S), BLACK)
        painter(img, k)
        dot = shape_mask(lambda d, x=x, y=y: d.ellipse(box(x - 22, y - 24, x - 4, y - 8), fill=255))
        paint(img, dot, (255, 255, 255), 0.55)
    finish(img, "paim_dock_launch.png")


def bell_mask():
    def shape(d):
        # dome + flared skirt
        d.ellipse(box(66, 34, 190, 150), fill=255)
        d.polygon(sc((66, 96), (190, 96), (206, 178), (220, 192), (36, 192), (50, 178)), fill=255)
        d.rounded_rectangle(box(28, 176, 228, 204), 14 * S, fill=255)
    return shape_mask(shape)


def make_bell():
    img = canvas()
    body = bell_mask()
    knob = shape_mask(lambda d: d.ellipse(box(110, 14, 146, 48), fill=255))
    clapper = shape_mask(lambda d: d.ellipse(box(100, 196, 156, 242), fill=255))
    union = ImageChops.lighter(ImageChops.lighter(body, knob), clapper)
    out = dilate(union, RIM * S)
    paint(img, ImageChops.offset(out, 4 * S, 6 * S), BLACK, 0.30)
    paint(img, out, BLACK)
    GOLD(img, knob)
    GOLD(img, clapper)
    paint(img, dilate(body, 4 * S), BLACK)
    GOLD(img, body)
    # rim band and a gloss stripe so it reads as metal at 12 pt
    band = shape_mask(lambda d: d.rounded_rectangle(box(28, 176, 228, 204), 14 * S, fill=255))
    paint(img, ImageChops.subtract(dilate(band, 3 * S), band), BLACK, 0.8)
    stripe = shape_mask(lambda d: d.rounded_rectangle(box(88, 64, 106, 150), 9 * S, fill=255))
    paint(img, stripe, (255, 255, 230), 0.75)
    finish(img, "paim_dock_bell.png")


def speaker_mask():
    return shape_mask(lambda d: (
        d.rounded_rectangle(box(22, 92, 82, 164), 10 * S, fill=255),
        d.polygon(sc((70, 96), (138, 40), (150, 44), (150, 212), (138, 216), (70, 160)), fill=255),
    ))


def make_speaker(muted):
    img = canvas()
    body = speaker_mask()
    outlined(img, body, white_body)
    cone = shape_mask(lambda d: d.rounded_rectangle(box(32, 104, 70, 152), 6 * S, fill=255))
    paint(img, cone, (150, 165, 185), 0.65)
    if muted:
        def cross(d):
            for a, b in (((170, 86), (232, 170)), ((232, 86), (170, 170))):
                d.line(sc(a, b), fill=255, width=24 * S)
                for p in (a, b):
                    d.ellipse(box(p[0] - 12, p[1] - 12, p[0] + 12, p[1] + 12), fill=255)
        x = shape_mask(cross)
        outlined(img, x, RED, rim=THIN + 2, shadow=False)
        finish(img, "paim_dock_speakerOff.png")
        return
    for r, w in ((46, 22), (86, 22)):
        def wave(d, r=r, w=w):
            d.arc(box(150 - r, 128 - r, 150 + r, 128 + r), -52, 52, fill=255, width=w * S)
        m = shape_mask(wave)
        # round caps
        for ang in (-52, 52):
            a = math.radians(ang)
            rr = r - w / 2
            cx, cy = 150 + rr * math.cos(a), 128 + rr * math.sin(a)
            cap = shape_mask(lambda d, cx=cx, cy=cy: d.ellipse(box(cx - w / 2, cy - w / 2, cx + w / 2, cy + w / 2), fill=255))
            m = ImageChops.lighter(m, cap)
        outlined(img, m, CYAN, rim=THIN + 2, shadow=False)
    finish(img, "paim_dock_speaker.png")


def make_send():
    """Paper plane pointing right."""
    img = canvas()
    plane = shape_mask(lambda d: d.polygon(sc((20, 46), (236, 128), (20, 210), (56, 128)), fill=255))
    outlined(img, plane, white_body)
    fold = shape_mask(lambda d: d.polygon(sc((56, 128), (236, 128), (20, 210)), fill=255))
    paint(img, fold, (60, 170, 240), 0.85)
    paint(img, shape_mask(lambda d: d.line(sc((56, 128), (230, 128)), fill=255, width=6 * S)), BLACK, 0.7)
    finish(img, "paim_dock_send.png")


def make_pc():
    img = canvas()
    frame = shape_mask(lambda d: d.rounded_rectangle(box(18, 36, 238, 178), 18 * S, fill=255))
    stand = shape_mask(lambda d: (
        d.polygon(sc((104, 170), (152, 170), (164, 214), (92, 214)), fill=255),
        d.rounded_rectangle(box(64, 204, 192, 228), 12 * S, fill=255),
    ))
    union = ImageChops.lighter(frame, stand)
    out = dilate(union, RIM * S)
    paint(img, ImageChops.offset(out, 4 * S, 6 * S), BLACK, 0.30)
    paint(img, out, BLACK)
    SILVER(img, stand)
    SILVER(img, frame)
    glass = shape_mask(lambda d: d.rounded_rectangle(box(38, 54, 218, 160), 8 * S, fill=255))
    paint(img, dilate(glass, 4 * S), BLACK)
    SCREEN(img, glass)
    shine = shape_mask(lambda d: d.polygon(sc((60, 60), (120, 60), (70, 154), (44, 154), (44, 90)), fill=255))
    paint(img, ImageChops.multiply(shine, glass), (255, 255, 255), 0.30)
    finish(img, "paim_dock_pc.png")


def make_bolt():
    img = canvas()
    bolt = shape_mask(lambda d: d.polygon(sc((150, 14), (52, 146), (118, 146), (96, 242), (204, 100), (134, 100), (170, 14)), fill=255))
    outlined(img, bolt, GOLD)
    finish(img, "paim_dock_bolt.png")


def make_badge():
    """Unread badge: red disc with a white ring; text is drawn on top at runtime."""
    img = canvas()
    disc = shape_mask(lambda d: d.ellipse(box(20, 20, 236, 236), fill=255))
    ring = dilate(disc, 14 * S)
    paint(img, ImageChops.offset(dilate(ring, 6 * S), 0, 8 * S), BLACK, 0.35)
    paint(img, dilate(ring, 6 * S), BLACK)
    paint(img, ring, (255, 255, 255))
    RED(img, disc)
    gloss = shape_mask(lambda d: d.ellipse(box(60, 40, 196, 116), fill=255))
    paint(img, ImageChops.multiply(gloss, disc), (255, 255, 255), 0.28)
    finish(img, "paim_dock_badge.png", 64)


def make_glow():
    """Soft white radial glow; tinted and faded by the dock."""
    size = 256
    img = Image.new("L", (size, size), 0)
    px = img.load()
    c = (size - 1) / 2
    for y in range(size):
        for x in range(size):
            r = math.hypot(x - c, y - c) / c
            v = max(0.0, 1.0 - r)
            px[x, y] = int(255 * (v ** 1.4))
    img = img.filter(ImageFilter.GaussianBlur(2))
    out = Image.new("RGBA", (size, size), (255, 255, 255, 0))
    out.putalpha(img)
    out = out.resize((64, 64), Image.LANCZOS)
    path = os.path.join(OUT, "paim_dock_glow.png")
    out.save(path)
    written.append(("paim_dock_glow.png", out))
    print("wrote", os.path.normpath(path))


def preview(path):
    cell = 140
    sheet = Image.new("RGBA", (cell * len(written), cell * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(sheet)
    d.rectangle((0, 0, sheet.width, cell), fill=(161, 88, 44, 255))
    d.rectangle((0, cell, sheet.width, cell * 2), fill=(40, 40, 52, 255))
    for i, (_, im) in enumerate(written):
        for row in range(2):
            big = im.resize((128, 128), Image.LANCZOS)
            sheet.alpha_composite(big, (i * cell + 6, row * cell + 6))
    sheet.save(path)
    print("preview", path)


if __name__ == "__main__":
    make_launch()
    make_bell()
    make_speaker(False)
    make_speaker(True)
    make_send()
    make_pc()
    make_bolt()
    make_badge()
    make_glow()
    if "--preview" in sys.argv:
        preview(sys.argv[sys.argv.index("--preview") + 1])
