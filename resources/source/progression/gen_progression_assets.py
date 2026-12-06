"""Renders every progression sprite (resources/paim_prog*.png).

Run from the repository root (needs Pillow and numpy):
    python resources/source/progression/gen_progression_assets.py

Everything is drawn white or grey so setColor() (a multiply) tints it in game.
Outlines stay black, highlights stay light. Shapes are signed distance fields
rendered at 4x and downsampled, so edges are clean at every Geode quality.
"""
import math
import os

import numpy as np
from PIL import Image

SS = 4
OUT = os.path.normpath(os.path.join(os.path.dirname(__file__), "..", ".."))

# light from the top-left (y grows downwards in image space).
LIGHT = np.array([-0.45, -0.89])
LIGHT = LIGHT / np.linalg.norm(LIGHT)


# --------------------------------------------------------------------------- #
# sdf primitives, coordinates in [-0.5, 0.5] across the canvas width.
# --------------------------------------------------------------------------- #

def grid(w, h):
    n = w * SS
    m = h * SS
    xs = (np.arange(n) + 0.5) / n - 0.5
    ys = ((np.arange(m) + 0.5) / m - 0.5) * (h / w)
    return np.meshgrid(xs, ys)


def circle(x, y, cx, cy, r):
    return np.hypot(x - cx, y - cy) - r


def round_box(x, y, cx, cy, hw, hh, r):
    qx = np.abs(x - cx) - hw + r
    qy = np.abs(y - cy) - hh + r
    out = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0))
    return out + np.minimum(np.maximum(qx, qy), 0) - r


def polygon(x, y, pts):
    pts = np.asarray(pts, dtype=np.float64)
    d = np.full(x.shape, np.inf)
    sign = np.ones(x.shape)
    n = len(pts)
    for i in range(n):
        ax, ay = pts[i]
        bx, by = pts[(i + 1) % n]
        ex, ey = bx - ax, by - ay
        wx, wy = x - ax, y - ay
        t = np.clip((wx * ex + wy * ey) / max(ex * ex + ey * ey, 1e-12), 0, 1)
        dx, dy = wx - ex * t, wy - ey * t
        d = np.minimum(d, dx * dx + dy * dy)
        c1 = y >= ay
        c2 = y < by
        c3 = ex * wy > ey * wx
        flip = (c1 & c2 & c3) | (~c1 & ~c2 & ~c3)
        sign = np.where(flip, -sign, sign)
    return sign * np.sqrt(d)


def star_pts(cx, cy, r_out, r_in, n, rot=-math.pi / 2):
    pts = []
    for i in range(n * 2):
        r = r_out if i % 2 == 0 else r_in
        a = rot + i * math.pi / n
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def ngon_pts(cx, cy, r, n, rot=-math.pi / 2):
    return [(cx + r * math.cos(rot + i * math.tau / n), cy + r * math.sin(rot + i * math.tau / n)) for i in range(n)]


def union(*ds):
    out = ds[0]
    for d in ds[1:]:
        out = np.minimum(out, d)
    return out


def smooth_union(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b * (1 - h) + a * h - k * h * (1 - h)


def subtract(a, b):
    return np.maximum(a, -b)


# --------------------------------------------------------------------------- #
# raster helpers
# --------------------------------------------------------------------------- #

class Canvas:
    def __init__(self, w, h=None):
        self.w = w
        self.h = h or w
        self.x, self.y = grid(self.w, self.h)
        self.px = 1.0 / (self.w * SS)
        self.rgb = np.zeros(self.x.shape + (3,))
        self.a = np.zeros(self.x.shape)

    def cover(self, d, soft=1.0):
        return np.clip(0.5 - d / (self.px * soft), 0, 1)

    def paint(self, alpha, value):
        """Source-over with a grey value (scalar or array) or rgb array."""
        value = np.asarray(value, dtype=np.float64)
        if value.ndim < 3:
            value = np.broadcast_to(value, self.a.shape)[..., None].repeat(3, axis=-1)
        alpha = np.clip(alpha, 0, 1)
        out_a = alpha + self.a * (1 - alpha)
        safe = np.where(out_a > 1e-6, out_a, 1)
        self.rgb = (value * alpha[..., None] + self.rgb * (self.a * (1 - alpha))[..., None]) / safe[..., None]
        self.a = out_a

    def save(self, name):
        img = np.dstack([np.clip(self.rgb, 0, 1), np.clip(self.a, 0, 1)])
        img = (img * 255 + 0.5).astype(np.uint8)
        im = Image.fromarray(img, "RGBA").resize((self.w, self.h), Image.LANCZOS)
        path = os.path.join(OUT, name)
        im.save(path, optimize=True)
        print("wrote", os.path.relpath(path))


def normal_of(d, px):
    gy, gx = np.gradient(d, px)
    length = np.hypot(gx, gy) + 1e-9
    return gx / length, gy / length


def shade_body(c, d, top, bottom, bevel, bevel_amt=0.35, y0=-0.5, y1=0.5):
    """Vertical gradient plus an inner bevel lit from the top-left."""
    t = np.clip((c.y - y0) / (y1 - y0), 0, 1)
    value = top + (bottom - top) * t
    nx, ny = normal_of(d, c.px)
    facing = -(nx * LIGHT[0] + ny * LIGHT[1])  # outward normal against light
    edge = np.clip(1 + d / bevel, 0, 1) ** 1.6  # 1 at the rim edge, 0 inside
    value = value + bevel_amt * edge * facing
    return np.clip(value, 0, 1)


def rim_layer(c, outer, hole, outline=0.022, top=1.0, bottom=0.70, bevel=0.05, studs=()):
    """Black outlined body with a recessed hole cut out for the face sprite."""
    # black base stops short of the hole centre: it doubles as the lip that sinks the face.
    base = subtract(outer - outline, hole + outline * 0.55) if hole is not None else outer - outline
    c.paint(c.cover(base), 0.0)
    body = subtract(outer, hole - outline * 0.7) if hole is not None else outer
    c.paint(c.cover(body), shade_body(c, outer, top, bottom, bevel))
    for (sx, sy, sr) in studs:
        sd = circle(c.x, c.y, sx, sy, sr)
        c.paint(c.cover(sd - outline * 0.5), 0.0)
        c.paint(c.cover(sd), shade_body(c, sd, 1.0, 0.55, sr, 0.45, sy - sr, sy + sr))


def face_layer(c, face, grow=0.012):
    d = face - grow
    t = np.clip((c.y - c.y.min()) / (c.y.max() - c.y.min()), 0, 1)
    value = 0.62 + 0.30 * t
    # inner shadow under the top lip.
    nx, ny = normal_of(d, c.px)
    depth = np.clip(1 + d / 0.07, 0, 1) ** 2
    value = value - 0.30 * depth * np.clip(-ny, 0, 1) + 0.10 * depth * np.clip(ny, 0, 1)
    c.paint(c.cover(d), np.clip(value, 0, 1))


def gloss_layer(c, face, cy, ry):
    """White sheen over the upper half of the face, clipped to it."""
    inside = c.cover(face + 0.012)
    e = ((c.y - cy) / ry) ** 2 + (c.x / 0.34) ** 2
    blob = np.clip(1 - e, 0, 1) ** 0.6
    fade = np.clip((cy + ry * 0.25 - c.y) / (ry * 0.5), 0, 1)
    c.paint(inside * blob * fade * 0.34, 1.0)


# --------------------------------------------------------------------------- #
# tier medals: rim (tinted with the tier), face (tinted dark), gloss (white).
# --------------------------------------------------------------------------- #

def shield_pts(scale=1.0, cy=0.0):
    pts = []
    top, bottom, half = -0.40, 0.45, 0.38
    for i in range(41):
        t = i / 40
        y = top + (bottom - top) * t
        s = max(0.0, (t - 0.28) / 0.72)
        w = half * (1 - s ** 1.7)
        pts.append((w * scale, (y - 0.02) * scale + cy))
    left = [(-px, py) for (px, py) in reversed(pts)]
    return pts + left


def crown_outer(x, y):
    base = circle(x, y, 0, 0.09, 0.355)
    band = round_box(x, y, 0, -0.17, 0.30, 0.07, 0.02)
    spikes = polygon(x, y, [
        (-0.33, -0.12), (-0.36, -0.38), (-0.18, -0.24), (0.0, -0.42),
        (0.18, -0.24), (0.36, -0.38), (0.33, -0.12),
    ])
    balls = union(circle(x, y, -0.36, -0.385, 0.04), circle(x, y, 0.36, -0.385, 0.04),
                  circle(x, y, 0.0, -0.43, 0.045))
    return union(smooth_union(base, union(band, spikes), 0.03), balls)


MEDALS = {
    "Round": dict(
        outer=lambda x, y: circle(x, y, 0, 0, 0.45),
        face=lambda x, y: circle(x, y, 0, 0, 0.315),
        studs=[(0.383 * math.cos(a), 0.383 * math.sin(a), 0.022) for a in
               [i * math.tau / 8 + math.pi / 8 for i in range(8)]],
        gloss=(-0.12, 0.22),
    ),
    "Shield": dict(
        outer=lambda x, y: polygon(x, y, shield_pts()) - 0.03,
        face=lambda x, y: polygon(x, y, shield_pts(0.70, -0.04)) - 0.02,
        studs=[(-0.27, -0.33, 0.024), (0.27, -0.33, 0.024)],
        gloss=(-0.16, 0.20),
    ),
    "Hex": dict(
        outer=lambda x, y: polygon(x, y, ngon_pts(0, 0, 0.46, 6)) - 0.02,
        face=lambda x, y: polygon(x, y, ngon_pts(0, 0, 0.32, 6)) - 0.02,
        studs=[(0.395 * math.cos(a), 0.395 * math.sin(a), 0.022) for a in
               [-math.pi / 2 + i * math.tau / 6 for i in range(6)]],
        gloss=(-0.12, 0.22),
    ),
    "Star": dict(
        outer=lambda x, y: smooth_union(polygon(x, y, star_pts(0, 0, 0.462, 0.35, 8, -math.pi / 2)) - 0.012,
                                        circle(x, y, 0, 0, 0.37), 0.02),
        face=lambda x, y: circle(x, y, 0, 0, 0.285),
        studs=[],
        gloss=(-0.11, 0.20),
    ),
    "Crown": dict(
        outer=crown_outer,
        face=lambda x, y: circle(x, y, 0, 0.10, 0.25),
        studs=[(-0.17, -0.17, 0.026), (0.0, -0.17, 0.03), (0.17, -0.17, 0.026)],
        gloss=(0.0, 0.18),
    ),
}


def render_medals():
    for name, spec in MEDALS.items():
        c = Canvas(256)
        rim_layer(c, spec["outer"](c.x, c.y), spec["face"](c.x, c.y), studs=spec["studs"])
        c.save(f"paim_progMedal{name}.png")

        c = Canvas(256)
        face_layer(c, spec["face"](c.x, c.y))
        c.save(f"paim_progMedal{name}Face.png")

        c = Canvas(256)
        gy, ry = spec["gloss"]
        gloss_layer(c, spec["face"](c.x, c.y), gy, ry)
        c.save(f"paim_progMedal{name}Gloss.png")


# --------------------------------------------------------------------------- #
# badge frames: one silhouette per rarity around a shared square well.
# --------------------------------------------------------------------------- #

def badge_base(x, y):
    return round_box(x, y, 0, 0, 0.395, 0.395, 0.11)


def badge_face(x, y):
    return round_box(x, y, 0, 0, 0.295, 0.295, 0.075)


def diamond(x, y, cx, cy, r):
    return (np.abs(x - cx) + np.abs(y - cy) - r) * 0.7071


def badge_outer(rarity, x, y):
    base = badge_base(x, y)
    if rarity == 1:
        return base
    if rarity == 2:
        tabs = union(round_box(x, y, -0.41, 0, 0.06, 0.13, 0.03), round_box(x, y, 0.41, 0, 0.06, 0.13, 0.03))
        return smooth_union(base, tabs, 0.02)
    if rarity == 3:
        studs = union(*[circle(x, y, sx * 0.355, sy * 0.355, 0.085) for sx in (-1, 1) for sy in (-1, 1)])
        return smooth_union(base, studs, 0.02)
    if rarity == 4:
        tips = union(diamond(x, y, 0, -0.36, 0.11), diamond(x, y, 0, 0.36, 0.11),
                     diamond(x, y, -0.36, 0, 0.11), diamond(x, y, 0.36, 0, 0.11))
        return smooth_union(base, tips, 0.02)
    if rarity == 5:
        wings = []
        for side in (-1, 1):
            for k, (oy, rot) in enumerate([(-0.20, 0.55), (0.0, 0.25), (0.20, -0.05)]):
                ang = rot * side
                lx = (x - side * 0.40) * math.cos(ang) + (y - oy) * math.sin(ang)
                ly = -(x - side * 0.40) * math.sin(ang) + (y - oy) * math.cos(ang)
                wings.append(np.hypot(lx / 0.085, ly / 0.045) - 1)
        wing = union(*wings) * 0.045
        crown = polygon(x, y, [(-0.16, -0.36), (-0.12, -0.445), (-0.05, -0.39), (0.0, -0.465),
                               (0.05, -0.39), (0.12, -0.445), (0.16, -0.36)])
        return smooth_union(smooth_union(base, wing, 0.02), crown, 0.02)
    burst = polygon(x, y, star_pts(0, 0, 0.468, 0.395, 12, -math.pi / 2)) - 0.008
    gem = diamond(x, y, 0, -0.425, 0.065)
    return union(smooth_union(base, burst, 0.015), gem)


def badge_studs(rarity):
    if rarity == 3:
        return [(sx * 0.355, sy * 0.355, 0.035) for sx in (-1, 1) for sy in (-1, 1)]
    if rarity in (4, 6):
        return [(sx * 0.335, sy * 0.335, 0.026) for sx in (-1, 1) for sy in (-1, 1)]
    if rarity == 5:
        return [(0.0, -0.395, 0.03)]
    return []


def render_badges():
    for rarity in range(1, 7):
        c = Canvas(256)
        rim_layer(c, badge_outer(rarity, c.x, c.y), badge_face(c.x, c.y), bevel=0.045,
                  studs=badge_studs(rarity))
        c.save(f"paim_progBadge{rarity}.png")

    c = Canvas(256)
    face_layer(c, badge_face(c.x, c.y))
    c.save("paim_progBadgeFace.png")

    c = Canvas(256)
    gloss_layer(c, badge_face(c.x, c.y), -0.13, 0.20)
    c.save("paim_progBadgeGloss.png")


# --------------------------------------------------------------------------- #
# effects and widgets
# --------------------------------------------------------------------------- #

def render_effects():
    c = Canvas(256)
    r = np.hypot(c.x, c.y)
    ring = np.abs(r - 0.43) - 0.045
    c.paint(c.cover(ring), 1.0)
    c.save("paim_progRing.png")

    c = Canvas(128)
    ang = np.arctan2(c.y, c.x)
    r = np.hypot(c.x, c.y)
    arms = np.maximum(np.abs(np.cos(ang * 2)) ** 18, 0)
    core = np.clip(1 - r / 0.10, 0, 1) ** 2
    spike = np.clip(1 - r / 0.48, 0, 1) ** 1.4 * arms
    c.paint(np.clip(core + spike, 0, 1), 1.0)
    c.save("paim_progSpark.png")

    c = Canvas(256)
    ang = np.arctan2(c.y, c.x)
    r = np.hypot(c.x, c.y)
    rays = (0.5 + 0.5 * np.cos(ang * 14)) ** 4
    fade = np.clip(1 - r / 0.5, 0, 1) ** 1.3 * np.clip(r / 0.10, 0, 1)
    c.paint(rays * fade * 0.85, 1.0)
    c.save("paim_progRays.png")


def capsule(c, outline, value_top, value_bottom, gloss):
    hh = c.h / c.w / 2
    outer = round_box(c.x, c.y, 0, 0, 0.5 - c.px * 2, hh - c.px * 2, hh - c.px * 2)
    if outline > 0:
        c.paint(c.cover(outer), 0.0)
    inner = outer + outline
    t = np.clip((c.y + hh) / (2 * hh), 0, 1)
    value = value_top + (value_bottom - value_top) * t
    c.paint(c.cover(inner), value)
    if gloss > 0:
        sheen = round_box(c.x, c.y, 0, -hh * 0.36, 0.5 - outline - hh * 0.45, hh * 0.20, hh * 0.20)
        c.paint(c.cover(sheen, 6) * gloss, 1.0)
    return inner


def render_widgets():
    # bar groove: baked dark, never tinted. 128x56 -> 32x14 points at uhd.
    c = Canvas(128, 56)
    inner = capsule(c, 0.032, 0.06, 0.16, 0.0)
    # inner shadow under the top edge.
    nx, ny = normal_of(inner, c.px)
    depth = np.clip(1 + inner / 0.05, 0, 1) ** 2 * c.cover(inner)
    c.paint(depth * np.clip(-ny, 0, 1) * 0.8, 0.0)
    c.save("paim_progBarTrack.png")

    c = Canvas(128, 56)
    capsule(c, 0.0, 1.0, 0.62, 0.55)
    c.save("paim_progBarFill.png")

    # pill for tabs, chips and filters: 96x48 -> 24x12 points.
    c = Canvas(96, 48)
    hh = c.h / c.w / 2
    outer = round_box(c.x, c.y, 0, 0, 0.5 - c.px * 2, hh - c.px * 2, 0.17)
    c.paint(c.cover(outer), 0.0)
    inner = outer + 0.04
    c.paint(c.cover(inner), shade_body(c, inner, 1.0, 0.72, 0.05, 0.25, -hh, hh))
    c.save("paim_progPill.png")


if __name__ == "__main__":
    render_medals()
    render_badges()
    render_effects()
    render_widgets()
