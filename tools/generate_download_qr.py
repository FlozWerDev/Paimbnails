#!/usr/bin/env python3
"""Generate the Paimbnails download QR as an ultra-compact native GD card.

The card is composed from the real GD textures (GJ_square01, square02b_001,
GJ_downloadsIcon_001, goldFont/bigFont) on a transparent background, so a
local Geometry Dash install is required. The Paimbnails logo sits in a compact
header row alongside the title, while the unobstructed EC-M QR (2-module quiet
zone) and URL caption share a single dark square02b_001 container.

Usage (NTFS workspace: deps live in .venv/lib/python3.13/site-packages):
    PYTHONPATH=.venv/lib/python3.13/site-packages python3 tools/generate_download_qr.py
    ... --lang en --resources "/path/to/Geometry Dash/Resources" --out qr.png
"""
from __future__ import annotations

import argparse
import os
import plistlib
import re
import sys
from pathlib import Path

import qrcode
from PIL import Image, ImageChops, ImageDraw

ROOT = Path(__file__).resolve().parent.parent

URL = "https://flozwer.org/paimbnails/download"
URL_LABEL = "flozwer.org/paimbnails/download"
LOGO_PATH = ROOT / "logo.png"
OUT_PATH = ROOT / "qr-paimbnails-download.png"

COPY = {
    "es": {"title": "Paimbnails", "subtitle": "Escanea para descargar"},
    "en": {"title": "Paimbnails", "subtitle": "Scan to download"},
}

GD_RESOURCE_CANDIDATES = [
    Path.home() / ".local/share/Steam/steamapps/common/Geometry Dash/Resources",
    Path.home() / ".steam/steam/steamapps/common/Geometry Dash/Resources",
    Path(r"C:\Program Files (x86)\Steam\steamapps\common\Geometry Dash\Resources"),
    Path(r"C:\Program Files\Steam\steamapps\common\Geometry Dash\Resources"),
]

# Layout in UHD pixels, sized tightly around the QR plate and unified URL strip.
SIDE_PAD_PX = 12
TOP_PAD_PX = 13
BOTTOM_PAD_PX = 12

HEADER_SLOT_PX = 46
HEADER_SLOT_PAD_PX = 4                # logo renders at 38x38 px inside the slot
HEADER_GAP_PX = 9
TITLE_SCALE = 0.36
SUBTITLE_SCALE = 0.16
TITLE_SUBTITLE_GAP_PX = 2
HEADER_TO_QR_GAP_PX = 7

QUIET_MODULES = 2
MODULE_PX = 11
QR_INSET_PAD_PX = 4
QR_PLATE_RADIUS_PX = 7

URL_STRIP_H_PX = 30
URL_STRIP_PAD_PX = 10
URL_ICON_GAP_PX = 6
URL_TEXT_SCALE = 0.30

QR_LIGHT = (255, 246, 230)            # warm cream plate
QR_DARK = (36, 22, 12)                # near-black brown modules
INSET_ALPHA = 95                      # square02b tinted black, like GD insets


# --------------------------------------------------------------------------- #
# Texture helpers
# --------------------------------------------------------------------------- #

def find_resources(custom: str | None) -> Path:
    if custom:
        path = Path(custom)
        if not path.is_dir():
            sys.exit(f"GD Resources folder not found: {path}")
        return path
    env = os.environ.get("GD_RESOURCES")
    for path in ([Path(env)] if env else []) + GD_RESOURCE_CANDIDATES:
        if path.is_dir():
            return path
    sys.exit("Could not find Geometry Dash Resources. Pass --resources <path> or set GD_RESOURCES.")


def load_texture(res: Path, name: str) -> Image.Image:
    """Load the best available quality and normalise it to UHD (4 px/pt)."""
    for suffix, factor in (("-uhd", 1), ("-hd", 2), ("", 4)):
        path = res / f"{name}{suffix}.png"
        if path.is_file():
            img = Image.open(path).convert("RGBA")
            if factor != 1:
                img = img.resize((img.width * factor, img.height * factor), Image.LANCZOS)
            return img
    sys.exit(f"Missing GD texture: {name}")


def load_frame(res: Path, sheet: str, frame: str) -> Image.Image | None:
    """Extract a trimmed sprite frame from a UHD TexturePacker sheet."""
    plist_path = res / f"{sheet}-uhd.plist"
    if not plist_path.is_file():
        return None
    with plist_path.open("rb") as f:
        info = plistlib.load(f).get("frames", {}).get(frame)
    if info is None:
        return None
    x, y, w, h = (round(float(v)) for v in re.findall(r"[-+]?\d*\.?\d+", info["textureRect"]))
    atlas = Image.open(res / f"{sheet}-uhd.png").convert("RGBA")
    if info.get("textureRotated"):
        return atlas.crop((x, y, x + h, y + w)).transpose(Image.Transpose.ROTATE_90)
    return atlas.crop((x, y, x + w, y + h))


def tint(img: Image.Image, color: tuple[int, int, int], opacity: int = 255) -> Image.Image:
    """Cocos setColor/setOpacity: multiply RGB, scale alpha."""
    r, g, b, a = img.split()
    rgb = ImageChops.multiply(Image.merge("RGB", (r, g, b)), Image.new("RGB", img.size, color))
    if opacity != 255:
        a = a.point(lambda v: v * opacity // 255)
    return Image.merge("RGBA", (*rgb.split(), a))


def nine_slice(tex: Image.Image, w: int, h: int, corner_scale: float = 1.0) -> Image.Image:
    """CCScale9Sprite with the default 1/3 insets. corner_scale shrinks the caps
    the same way setScale() on a larger content size does in-game."""
    cw, ch = tex.width // 3, tex.height // 3
    dw, dh = max(1, round(cw * corner_scale)), max(1, round(ch * corner_scale))
    xs_src = [0, cw, tex.width - cw, tex.width]
    ys_src = [0, ch, tex.height - ch, tex.height]
    xs_dst = [0, dw, w - dw, w]
    ys_dst = [0, dh, h - dh, h]
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    for row in range(3):
        for col in range(3):
            src = tex.crop((xs_src[col], ys_src[row], xs_src[col + 1], ys_src[row + 1]))
            size = (xs_dst[col + 1] - xs_dst[col], ys_dst[row + 1] - ys_dst[row])
            if size[0] > 0 and size[1] > 0:
                out.paste(src.resize(size, Image.LANCZOS), (xs_dst[col], ys_dst[row]))
    return out


# --------------------------------------------------------------------------- #
# BMFont (goldFont / bigFont) renderer
# --------------------------------------------------------------------------- #

class BMFont:
    _kv = re.compile(r'(\w+)=("[^"]*"|\S+)')

    def __init__(self, res: Path, name: str):
        fnt = res / f"{name}-uhd.fnt"
        self.chars: dict[int, dict[str, int]] = {}
        self.kerning: dict[tuple[int, int], int] = {}
        page = None
        for line in fnt.read_text(encoding="utf-8").splitlines():
            tag, _, rest = line.partition(" ")
            fields = {k: v.strip('"') for k, v in self._kv.findall(rest)}
            if tag == "common":
                self.line_height = int(fields["lineHeight"])
                self.base = int(fields["base"])
            elif tag == "page":
                page = fields["file"]
            elif tag == "char":
                self.chars[int(fields["id"])] = {k: int(fields[k]) for k in (
                    "x", "y", "width", "height", "xoffset", "yoffset", "xadvance")}
            elif tag == "kerning":
                self.kerning[(int(fields["first"]), int(fields["second"]))] = int(fields["amount"])
        self.atlas = Image.open(res / page).convert("RGBA")

    def render(self, text: str, scale: float, color=(255, 255, 255)) -> Image.Image:
        glyphs, pen, prev = [], 0, None
        for ch in text:
            code = ord(ch)
            info = self.chars.get(code) or self.chars.get(ord("?"))
            if prev is not None:
                pen += self.kerning.get((prev, code), 0)
            glyphs.append((pen, info))
            pen += info["xadvance"]
            prev = code
        width = max(pen, max((x + g["xoffset"] + g["width"] for x, g in glyphs), default=0))
        line = Image.new("RGBA", (width + 4, self.line_height + 4), (0, 0, 0, 0))
        for x, g in glyphs:
            if g["width"] and g["height"]:
                crop = self.atlas.crop((g["x"], g["y"], g["x"] + g["width"], g["y"] + g["height"]))
                line.alpha_composite(crop, (x + g["xoffset"] + 2, g["yoffset"] + 2))
        line = line.crop(line.getbbox() or (0, 0, 1, 1))
        if color != (255, 255, 255):
            line = tint(line, color)
        size = (max(1, round(line.width * scale)), max(1, round(line.height * scale)))
        return line.resize(size, Image.LANCZOS)

    def render_fit(self, text: str, scale: float, max_w_px: int, color=(255, 255, 255)) -> Image.Image:
        """limitLabelWidth: shrink the scale until the label fits."""
        img = self.render(text, scale, color)
        if img.width > max_w_px:
            img = self.render(text, scale * max_w_px / img.width, color)
        return img


# --------------------------------------------------------------------------- #
# QR
# --------------------------------------------------------------------------- #

def build_qr(module_px: int) -> tuple[Image.Image, int, int]:
    qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_M, border=0, box_size=1)
    qr.add_data(URL)
    qr.make(fit=True)
    modules = qr.modules
    n = len(modules)
    size = (n + 2 * QUIET_MODULES) * module_px
    img = Image.new("RGBA", (size, size), QR_LIGHT + (255,))
    draw = ImageDraw.Draw(img)
    for row in range(n):
        for col in range(n):
            if modules[row][col]:
                x = (col + QUIET_MODULES) * module_px
                y = (row + QUIET_MODULES) * module_px
                draw.rectangle([x, y, x + module_px - 1, y + module_px - 1], fill=QR_DARK)
    return img, n, qr.version


def build_header_logo(res: Path, slot_px: int, pad_px: int) -> Image.Image:
    """Cropped Paimbnails logo sitting inside a dark GD square02b icon slot."""
    slot = tint(nine_slice(load_texture(res, "square02b_001"), slot_px, slot_px, 0.14),
                (0, 0, 0), INSET_ALPHA)
    logo = Image.open(LOGO_PATH).convert("RGBA")
    bbox = logo.getbbox()
    if bbox is not None:
        logo = logo.crop(bbox)
    logo_px = slot_px - 2 * pad_px
    logo = logo.resize((logo_px, logo_px), Image.LANCZOS)
    slot.alpha_composite(logo, (pad_px, pad_px))
    return slot


# --------------------------------------------------------------------------- #
# Card
# --------------------------------------------------------------------------- #

def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--lang", choices=sorted(COPY), default="es")
    parser.add_argument("--resources", help="Geometry Dash Resources folder")
    parser.add_argument("--out", type=Path, default=OUT_PATH)
    args = parser.parse_args()

    res = find_resources(args.resources)
    copy = COPY[args.lang]
    gold, big = BMFont(res, "goldFont"), BMFont(res, "bigFont")

    # Build the unobstructed QR first and size the card tightly around it.
    qr_img, n, version = build_qr(MODULE_PX)
    inset_w = qr_img.width + 2 * QR_INSET_PAD_PX
    inset_h = QR_INSET_PAD_PX + qr_img.height + URL_STRIP_H_PX
    W = inset_w + 2 * SIDE_PAD_PX
    cx = W / 2

    # Header row: logo slot on the left, title + subtitle stacked on the right.
    slot = build_header_logo(res, HEADER_SLOT_PX, HEADER_SLOT_PAD_PX)
    max_text_w = inset_w - HEADER_SLOT_PX - HEADER_GAP_PX
    title_img = gold.render_fit(copy["title"], TITLE_SCALE, max_text_w)
    sub_img = big.render_fit(copy["subtitle"], SUBTITLE_SCALE, max_text_w)
    text_w = max(title_img.width, sub_img.width)
    text_h = title_img.height + TITLE_SUBTITLE_GAP_PX + sub_img.height
    header_w = HEADER_SLOT_PX + HEADER_GAP_PX + text_w
    header_h = max(HEADER_SLOT_PX, text_h)

    inset_x = SIDE_PAD_PX
    inset_y = TOP_PAD_PX + header_h + HEADER_TO_QR_GAP_PX
    H = inset_y + inset_h + BOTTOM_PAD_PX

    # Brown GJ_square01 window on a transparent canvas (drop it straight into OBS).
    canvas = nine_slice(load_texture(res, "GJ_square01"), W, H, corner_scale=0.36)

    header_x = round(cx - header_w / 2)
    header_y = TOP_PAD_PX
    slot_y = round(header_y + (header_h - HEADER_SLOT_PX) / 2)
    canvas.alpha_composite(slot, (header_x, slot_y))

    text_x = header_x + HEADER_SLOT_PX + HEADER_GAP_PX
    text_y = round(header_y + (header_h - text_h) / 2)
    canvas.alpha_composite(title_img, (text_x, text_y))
    canvas.alpha_composite(sub_img, (text_x, text_y + title_img.height + TITLE_SUBTITLE_GAP_PX))

    # Unified dark square02b inset containing both the QR plate and URL strip.
    inset = tint(nine_slice(load_texture(res, "square02b_001"), inset_w, inset_h, 0.18),
                 (0, 0, 0), INSET_ALPHA)
    canvas.alpha_composite(inset, (inset_x, inset_y))
    qr_x, qr_y = inset_x + QR_INSET_PAD_PX, inset_y + QR_INSET_PAD_PX
    plate = Image.new("L", qr_img.size, 0)
    ImageDraw.Draw(plate).rounded_rectangle([0, 0, qr_img.width - 1, qr_img.height - 1],
                                            radius=QR_PLATE_RADIUS_PX, fill=255)
    canvas.paste(qr_img, (qr_x, qr_y), plate)

    # URL caption strip inside the bottom of the unified dark inset.
    strip_y = qr_y + qr_img.height
    strip_h = URL_STRIP_H_PX
    icon = load_frame(res, "GJ_GameSheet03", "GJ_downloadsIcon_001.png")
    icon_block = 0
    if icon is not None:
        icon = icon.crop(icon.getbbox())
        icon_h = round(strip_h * 0.66)
        icon = icon.resize((round(icon.width * icon_h / icon.height), icon_h), Image.LANCZOS)
        icon_block = icon.width + URL_ICON_GAP_PX
    max_url_w = inset_w - 2 * URL_STRIP_PAD_PX - icon_block
    url_img = gold.render_fit(URL_LABEL, URL_TEXT_SCALE, max_url_w)
    pill_content_w = icon_block + url_img.width
    content_x = round(inset_x + (inset_w - pill_content_w) / 2)
    if icon is not None:
        canvas.alpha_composite(icon, (content_x, round(strip_y + (strip_h - icon.height) / 2)))
        content_x += icon_block
    canvas.alpha_composite(url_img, (content_x, round(strip_y + (strip_h - url_img.height) / 2)))

    args.out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(args.out, optimize=True)

    print(f"url={URL}")
    print(f"version={version} modules={n}x{n} ec=M quiet_zone={QUIET_MODULES} module_px={MODULE_PX}")
    print(f"image={W}x{H}")
    verify(args.out)
    print(f"saved={args.out}")


def verify(path: Path) -> None:
    try:
        from pyzbar.pyzbar import decode
    except ImportError:
        print("verify=skipped (pyzbar not installed)")
        return
    card = Image.open(path).convert("RGBA")
    results = []
    for backdrop in ("black", "white"):
        full = Image.new("RGBA", card.size, backdrop)
        full.alpha_composite(card)
        for width in (full.width, 240, 160, 120):
            img = full.resize((width, round(full.height * width / full.width)), Image.LANCZOS)
            data = [d.data.decode() for d in decode(img.convert("L"))]
            results.append(f"{backdrop}@{width}px={'ok' if URL in data else 'FAIL'}")
    print("verify=" + " ".join(results))
    if any(r.endswith("FAIL") for r in results):
        sys.exit("QR failed to decode at one or more sizes")


if __name__ == "__main__":
    main()
