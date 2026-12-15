"""Generates custom GD-styled achievement SVGs and PNG sprites for Paimbnails.

Outputs:
  - Editable SVG sources in resources/source/achievements/svg/*.svg
  - 38 RGBA PNG assets in resources/ (128x128 hub icon, 160x160 frames/trophy/glyphs, 64x64 stamps)

Run from the repository root:
  python3 resources/source/achievements/gen_achievement_assets.py
  PYTHONPATH=$(echo .venv/lib/python*/site-packages) python3 resources/source/achievements/gen_achievement_assets.py --preview /tmp/preview.png
"""

import argparse
import math
from pathlib import Path

import cairo
import gi

gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
SVG_DIR = Path(__file__).resolve().parent / "svg"
OUT_DIR = ROOT / "resources"

OUTLINE = "#120d1d"


def svg_doc(body: str, defs: str = "", size: int = 128) -> str:
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" '
        f'viewBox="0 0 {size} {size}">\n'
        f"  <defs>\n{defs}\n  </defs>\n"
        f"{body}\n"
        f"</svg>\n"
    )


def grad_v(gid: str, stops: list[tuple[float, str]]) -> str:
    lines = [f'    <linearGradient id="{gid}" x1="0" y1="0" x2="0" y2="1">']
    for off, col in stops:
        lines.append(f'      <stop offset="{off}" stop-color="{col}"/>')
    lines.append("    </linearGradient>")
    return "\n".join(lines)


def grad_d(gid: str, stops: list[tuple[float, str]]) -> str:
    lines = [f'    <linearGradient id="{gid}" x1="0" y1="0" x2="1" y2="1">']
    for off, col in stops:
        lines.append(f'      <stop offset="{off}" stop-color="{col}"/>')
    lines.append("    </linearGradient>")
    return "\n".join(lines)


def grad_r(gid: str, stops: list[tuple[float, str]], cx=0.5, cy=0.38, r=0.68) -> str:
    lines = [f'    <radialGradient id="{gid}" cx="{cx}" cy="{cy}" r="{r}">']
    for off, col in stops:
        lines.append(f'      <stop offset="{off}" stop-color="{col}"/>')
    lines.append("    </radialGradient>")
    return "\n".join(lines)


def star_poly(cx: float, cy: float, r_out: float, r_in: float, n: int = 5, rot: float = -math.pi / 2) -> str:
    pts = []
    for i in range(n * 2):
        r = r_out if i % 2 == 0 else r_in
        a = rot + i * math.pi / n
        pts.append(f"{cx + r * math.cos(a):.2f},{cy + r * math.sin(a):.2f}")
    return " ".join(pts)


def sparkle_path(cx: float, cy: float, r: float) -> str:
    ri = r * 0.30
    return (
        f"M{cx:.2f} {cy - r:.2f} "
        f"Q{cx + ri * 0.4:.2f} {cy - ri * 0.4:.2f} {cx + r:.2f} {cy:.2f} "
        f"Q{cx + ri * 0.4:.2f} {cy + ri * 0.4:.2f} {cx:.2f} {cy + r:.2f} "
        f"Q{cx - ri * 0.4:.2f} {cy + ri * 0.4:.2f} {cx - r:.2f} {cy:.2f} "
        f"Q{cx - ri * 0.4:.2f} {cy - ri * 0.4:.2f} {cx:.2f} {cy - r:.2f} Z"
    )


def common_defs() -> str:
    return "\n".join([
        grad_v("gold", [(0.0, "#fff8b8"), (0.38, "#ffd43b"), (0.78, "#f59f00"), (1.0, "#c96a00")]),
        grad_v("goldBright", [(0.0, "#ffffff"), (0.3, "#ffe875"), (1.0, "#ffad14")]),
        grad_v("cyan", [(0.0, "#b8ffff"), (0.35, "#33e6ff"), (0.85, "#0099e6"), (1.0, "#005ea8")]),
        grad_v("blue", [(0.0, "#8cc8ff"), (0.45, "#2f80ed"), (1.0, "#144299")]),
        grad_v("blurple", [(0.0, "#b4beff"), (0.4, "#6c7cff"), (1.0, "#3b47b8")]),
        grad_v("green", [(0.0, "#c8ff8c"), (0.4, "#4be33b"), (0.88, "#18a82e"), (1.0, "#0b6e1d")]),
        grad_v("purple", [(0.0, "#f0b8ff"), (0.45, "#b84dff"), (1.0, "#6118a8")]),
        grad_v("pink", [(0.0, "#ffd1ec"), (0.42, "#ff5ca8"), (1.0, "#b81466")]),
        grad_v("red", [(0.0, "#ffb0a3"), (0.42, "#f03e3e"), (1.0, "#991119")]),
        grad_v("orange", [(0.0, "#ffe099"), (0.45, "#ff881a"), (1.0, "#b84400")]),
        grad_v("silver", [(0.0, "#ffffff"), (0.5, "#d8e3f0"), (1.0, "#8596ad")]),
        grad_v("dark", [(0.0, "#4a4e69"), (0.55, "#282b3d"), (1.0, "#161824")]),
        grad_v("wood", [(0.0, "#ffe4b5"), (0.45, "#e3a857"), (1.0, "#945a20")]),
        grad_v("gloss", [(0.0, "rgba(255,255,255,0.45)"), (1.0, "rgba(255,255,255,0.0)")]),
        '    <filter id="dropShadow" x="-20%" y="-20%" width="140%" height="140%">'
        '<feGaussianBlur stdDeviation="2.0"/></filter>',
    ])


# --------------------------------------------------------------------------- #
# 1. Frames (5)
# --------------------------------------------------------------------------- #

def make_frame_svg(
    rim_stops: list[tuple[float, str]],
    face_stops: list[tuple[float, str]],
    inner_ring: str,
    stud_fill: str,
    outline_col: str = "#120d1d",
    accent_style: str = "studs",
) -> str:
    defs = "\n".join([
        grad_d("rimGrad", rim_stops),
        grad_r("faceGrad", face_stops, cx=0.5, cy=0.35, r=0.72),
        grad_v("glossGrad", [(0.0, "#ffffff"), (1.0, "#ffffff")]),
        '    <linearGradient id="topGloss" x1="0" y1="0" x2="0" y2="1">'
        '<stop offset="0" stop-color="#ffffff" stop-opacity="0.34"/>'
        '<stop offset="1" stop-color="#ffffff" stop-opacity="0.0"/></linearGradient>',
        '    <clipPath id="faceClip">'
        '<rect x="19" y="19" width="90" height="90" rx="18"/></clipPath>',
        '    <filter id="softBlur" x="-20%" y="-20%" width="140%" height="140%">'
        '<feGaussianBlur stdDeviation="1.8"/></filter>',
    ])

    corner_details = []
    corners = [(18, 18), (110, 18), (18, 110), (110, 110)]
    if accent_style == "diamonds":
        for cx, cy in corners:
            corner_details.append(
                f'<polygon points="{cx},{cy-6.5} {cx+6.5},{cy} {cx},{cy+6.5} {cx-6.5},{cy}" '
                f'fill="{stud_fill}" stroke="{outline_col}" stroke-width="2.6" stroke-linejoin="round"/>'
            )
    elif accent_style == "gems":
        for cx, cy in corners:
            corner_details.append(
                f'<circle cx="{cx}" cy="{cy}" r="5.4" fill="{stud_fill}" stroke="{outline_col}" stroke-width="2.5"/>'
                f'<circle cx="{cx-1.3}" cy="{cy-1.3}" r="1.6" fill="#ffffff" opacity="0.85"/>'
            )
    elif accent_style == "stars":
        for cx, cy in corners:
            corner_details.append(
                f'<path d="{sparkle_path(cx, cy, 7.2)}" fill="{stud_fill}" stroke="{outline_col}" stroke-width="2.2" stroke-linejoin="round"/>'
            )
    else:
        for cx, cy in corners:
            corner_details.append(
                f'<circle cx="{cx}" cy="{cy}" r="4.5" fill="{stud_fill}" stroke="{outline_col}" stroke-width="2.4"/>'
                f'<circle cx="{cx-1.1}" cy="{cy-1.1}" r="1.2" fill="#ffffff" opacity="0.7"/>'
            )

    extra_crown = ""
    if accent_style == "gems":
        extra_crown = (
            f'<polygon points="64,4 71,12 64,20 57,12" fill="{stud_fill}" '
            f'stroke="{outline_col}" stroke-width="2.4" stroke-linejoin="round"/>'
        )
    elif accent_style == "stars":
        extra_crown = (
            f'<path d="{sparkle_path(64, 11, 7.5)}" fill="{stud_fill}" '
            f'stroke="{outline_col}" stroke-width="2.2" stroke-linejoin="round"/>'
        )

    body = f"""  <rect x="8" y="10.5" width="112" height="112" rx="25" fill="#000000" opacity="0.42" filter="url(#softBlur)"/>
  <rect x="8" y="8" width="112" height="112" rx="25" fill="url(#rimGrad)" stroke="{outline_col}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M26 12.5 H102" stroke="#ffffff" stroke-opacity="0.45" stroke-width="3" stroke-linecap="round"/>
  <rect x="19" y="19" width="90" height="90" rx="18" fill="url(#faceGrad)" stroke="{outline_col}" stroke-width="3.6" stroke-linejoin="round"/>
  <rect x="22.5" y="22.5" width="83" height="83" rx="15" fill="none" stroke="{inner_ring}" stroke-opacity="0.72" stroke-width="1.8"/>
  <g clip-path="url(#faceClip)">
    <ellipse cx="64" cy="24" rx="52" ry="28" fill="url(#topGloss)"/>
  </g>
  {"".join(corner_details)}
  {extra_crown}"""
    return svg_doc(body, defs)


# --------------------------------------------------------------------------- #
# 2. Trophy & Hub Icons + Stamps
# --------------------------------------------------------------------------- #

def make_trophy_svg(hub_style: bool = False) -> str:
    defs = common_defs()
    if hub_style:
        body = f"""  <g opacity="0.40" filter="url(#dropShadow)" transform="translate(0,3.5)">
    <path d="M36 28 H92 V56 C92 77 79 90 64 90 C49 90 36 77 36 56 Z"/>
    <rect x="44" y="102" width="40" height="12" rx="4"/>
  </g>
  <g stroke="{OUTLINE}" stroke-width="8" stroke-linejoin="round" stroke-linecap="round" fill="none">
    <path d="M36 33 H22 C15 33 13 48 21 57 C27 64 36 65 40 65"/>
    <path d="M92 33 H106 C113 33 115 48 107 57 C101 64 92 65 88 65"/>
  </g>
  <g stroke="#d97706" stroke-width="4" stroke-linejoin="round" stroke-linecap="round" fill="none">
    <path d="M36 33 H22 C15 33 13 48 21 57 C27 64 36 65 40 65"/>
    <path d="M92 33 H106 C113 33 115 48 107 57 C101 64 92 65 88 65"/>
  </g>
  <path d="M36 33 H22 C15 33 13 48 21 57 C27 64 36 65 40 65" stroke="#ffe066" stroke-width="2" fill="none"/>
  <path d="M92 33 H106 C113 33 115 48 107 57 C101 64 92 65 88 65" stroke="#ffe066" stroke-width="2" fill="none"/>
  <rect x="57" y="84" width="14" height="18" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5"/>
  <rect x="38" y="100" width="52" height="14" rx="5" fill="url(#wood)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="46" y="96" width="36" height="8" rx="3" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <path d="M33 22 H95 L91 56 C89 77 77 88 64 88 C51 88 39 77 37 56 Z" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <rect x="30" y="18" width="68" height="11" rx="5.5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <path d="M41 34 L44 62 C45 68 49 74 53 77" stroke="#ffffff" stroke-opacity="0.55" stroke-width="4.5" stroke-linecap="round" fill="none"/>
  <polygon points="{star_poly(64, 53, 15, 6.5)}" fill="#fff7cc" stroke="#a65200" stroke-width="2.6" stroke-linejoin="round"/>
  <path d="{sparkle_path(103, 20, 8)}" fill="#ffffff" stroke="{OUTLINE}" stroke-width="2.2" stroke-linejoin="round"/>
  <path d="{sparkle_path(22, 24, 6)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2" stroke-linejoin="round"/>"""
        return svg_doc(body, defs)

    body = f"""  <g opacity="0.42" filter="url(#dropShadow)" transform="translate(0,3)">
    <path d="M34 24 H94 L89 58 C87 77 76 89 64 89 C52 89 41 77 39 58 Z"/>
    <rect x="38" y="100" width="52" height="13" rx="4"/>
  </g>
  <path d="M35 32 H21 C14 32 12 47 20 56 C26 63 35 64 39 64" fill="none" stroke="{OUTLINE}" stroke-width="9" stroke-linecap="round"/>
  <path d="M93 32 H107 C114 32 116 47 108 56 C102 63 93 64 89 64" fill="none" stroke="{OUTLINE}" stroke-width="9" stroke-linecap="round"/>
  <path d="M35 32 H21 C14 32 12 47 20 56 C26 63 35 64 39 64" fill="none" stroke="#f59f00" stroke-width="4.5" stroke-linecap="round"/>
  <path d="M93 32 H107 C114 32 116 47 108 56 C102 63 93 64 89 64" fill="none" stroke="#f59f00" stroke-width="4.5" stroke-linecap="round"/>
  <rect x="57" y="83" width="14" height="16" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5"/>
  <rect x="36" y="100" width="56" height="14" rx="5" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="46" y="95" width="36" height="8" rx="3.5" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <rect x="52" y="104" width="24" height="5" rx="2" fill="url(#goldBright)"/>
  <path d="M33 22 H95 L90 56 C88 76 77 88 64 88 C51 88 40 76 38 56 Z" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <rect x="29" y="17" width="70" height="11" rx="5.5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <path d="M41 33 L44 61 C45 68 49 74 53 77" stroke="#ffffff" stroke-opacity="0.58" stroke-width="4.5" stroke-linecap="round" fill="none"/>
  <polygon points="{star_poly(64, 53, 15.5, 6.8)}" fill="#fff7cc" stroke="#994d00" stroke-width="2.8" stroke-linejoin="round"/>
  <path d="{sparkle_path(104, 18, 7.5)}" fill="#fff8c9" stroke="{OUTLINE}" stroke-width="2.2"/>"""
    return svg_doc(body, defs)


def make_lock_stamp_svg() -> str:
    defs = common_defs()
    body = f"""  <circle cx="64" cy="64" r="52" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="9"/>
  <path d="M44 58 V46 C44 33 53 25 64 25 C75 25 84 33 84 46 V58" fill="none" stroke="#0c0914" stroke-width="15" stroke-linecap="round"/>
  <path d="M44 58 V46 C44 33 53 25 64 25 C75 25 84 33 84 46 V58" fill="none" stroke="url(#silver)" stroke-width="8" stroke-linecap="round"/>
  <rect x="34" y="54" width="60" height="44" rx="10" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="7"/>
  <path d="M42 61 H86" stroke="#ffffff" stroke-opacity="0.5" stroke-width="3.5" stroke-linecap="round"/>
  <circle cx="64" cy="72" r="6.5" fill="{OUTLINE}"/>
  <rect x="60.5" y="74" width="7" height="12" rx="3" fill="{OUTLINE}"/>"""
    return svg_doc(body, defs)


def make_check_stamp_svg() -> str:
    defs = common_defs()
    body = f"""  <circle cx="64" cy="64" r="52" fill="url(#green)" stroke="{OUTLINE}" stroke-width="9"/>
  <path d="M28 40 C38 24 55 18 76 20" fill="none" stroke="#ffffff" stroke-opacity="0.45" stroke-width="6" stroke-linecap="round"/>
  <path d="M37 66 L56 85 L93 45" fill="none" stroke="#0a4a16" stroke-width="17" stroke-linecap="round" stroke-linejoin="round"/>
  <path d="M37 64 L56 83 L93 43" fill="none" stroke="#ffffff" stroke-width="11" stroke-linecap="round" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


# --------------------------------------------------------------------------- #
# 3. 29 Achievement Glyphs (all inside ~[16..112] safe zone)
# --------------------------------------------------------------------------- #

def glyph_secret() -> str:
    defs = common_defs()
    body = f"""  <circle cx="64" cy="64" r="40" fill="url(#purple)" opacity="0.22"/>
  <path d="M45 43 C45 27 56 20 67 20 C79 20 88 28 88 40 C88 51 79 56 71 61 C66 64 64 67 64 73"
        fill="none" stroke="{OUTLINE}" stroke-width="19" stroke-linecap="round"/>
  <path d="M45 43 C45 27 56 20 67 20 C79 20 88 28 88 40 C88 51 79 56 71 61 C66 64 64 67 64 73"
        fill="none" stroke="url(#goldBright)" stroke-width="10.5" stroke-linecap="round"/>
  <circle cx="64" cy="96" r="10.5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="{sparkle_path(30, 34, 8)}" fill="#f0b8ff" stroke="{OUTLINE}" stroke-width="2.5"/>
  <path d="{sparkle_path(99, 76, 9)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2.5"/>
  <path d="{sparkle_path(35, 92, 6)}" fill="#b8ffff" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_snow_snow() -> str:
    defs = common_defs()
    body = f"""  <circle cx="64" cy="83" r="24" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <circle cx="64" cy="54" r="18" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <path d="M72 67 L79 86" fill="none" stroke="{OUTLINE}" stroke-width="13" stroke-linecap="round"/>
  <path d="M47 66 Q64 74 81 66" fill="none" stroke="{OUTLINE}" stroke-width="14" stroke-linecap="round"/>
  <path d="M72 67 L79 86" fill="none" stroke="url(#red)" stroke-width="7.5" stroke-linecap="round"/>
  <path d="M47 66 Q64 74 81 66" fill="none" stroke="url(#red)" stroke-width="8.5" stroke-linecap="round"/>
  <rect x="44" y="34" width="40" height="6.5" rx="3" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="4"/>
  <rect x="51" y="17" width="26" height="19" rx="3" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <rect x="52" y="30" width="24" height="4.5" fill="url(#red)"/>
  <circle cx="57.5" cy="51" r="2.8" fill="{OUTLINE}"/>
  <circle cx="70.5" cy="51" r="2.8" fill="{OUTLINE}"/>
  <polygon points="64,54 81,58 64,61" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="3" stroke-linejoin="round"/>
  <circle cx="64" cy="80" r="2.4" fill="{OUTLINE}"/>
  <circle cx="64" cy="90" r="2.4" fill="{OUTLINE}"/>
  <path d="{sparkle_path(26, 36, 7)}" fill="#b8ffff" stroke="{OUTLINE}" stroke-width="2"/>
  <path d="{sparkle_path(101, 40, 7.5)}" fill="#b8ffff" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_join_discord() -> str:
    defs = common_defs()
    body = f"""  <path d="M24 34 C24 25 31 19 40 19 H88 C97 19 104 25 104 34 V76 C104 85 97 91 88 91 H55 L34 108 V91 H40 C31 91 24 85 24 76 Z"
        fill="url(#blurple)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <path d="M34 26 H94" stroke="#ffffff" stroke-opacity="0.4" stroke-width="3.5" stroke-linecap="round"/>
  <path d="M44 40 C52 36 76 36 84 40 L90 66 C83 72 75 73 70 69 L67 65 H61 L58 69 C53 73 45 72 38 66 Z"
        fill="#ffffff" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>
  <circle cx="54" cy="54" r="5" fill="#4e5bf2"/>
  <circle cx="74" cy="54" r="5" fill="#4e5bf2"/>
  <path d="{sparkle_path(100, 23, 7)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_follow_flozwer() -> str:
    defs = common_defs()
    body = f"""  <polygon points="{star_poly(60, 66, 38, 17.5)}" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <polygon points="{star_poly(60, 66, 22, 10)}" fill="#fff8c9" opacity="0.45"/>
  <path d="M44 26 L51 15 L60 24 L69 15 L76 26 Z" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>
  <circle cx="91" cy="85" r="18" fill="url(#green)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M91 76 V94 M82 85 H100" stroke="#ffffff" stroke-width="6" stroke-linecap="round"/>"""
    return svg_doc(body, defs)


def glyph_visit_github() -> str:
    defs = common_defs() + "\n" + grad_v("slate", [(0.0, "#6c76a8"), (0.55, "#424a73"), (1.0, "#262b47")])
    body = f"""  <rect x="22" y="22" width="84" height="84" rx="22" fill="url(#slate)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="26.5" y="26.5" width="75" height="75" rx="18" fill="none" stroke="#99a8e8" stroke-opacity="0.45" stroke-width="2"/>
  <path d="M46 42 V86" stroke="{OUTLINE}" stroke-width="13" stroke-linecap="round"/>
  <path d="M46 70 C46 56 80 60 80 46" fill="none" stroke="{OUTLINE}" stroke-width="13" stroke-linecap="round"/>
  <path d="M46 42 V86" stroke="url(#cyan)" stroke-width="7.5" stroke-linecap="round"/>
  <path d="M46 70 C46 56 80 60 80 46" fill="none" stroke="url(#goldBright)" stroke-width="7.5" stroke-linecap="round"/>
  <circle cx="46" cy="40" r="9" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="4.2"/>
  <circle cx="46" cy="86" r="9" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="4.2"/>
  <circle cx="80" cy="44" r="9" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4.2"/>"""
    return svg_doc(body, defs)


def glyph_visit_website() -> str:
    defs = common_defs()
    body = f"""  <circle cx="61" cy="61" r="37" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="6"/>
  <ellipse cx="61" cy="61" rx="18" ry="37" fill="none" stroke="#ffffff" stroke-opacity="0.65" stroke-width="3.5"/>
  <path d="M26 61 H96 M31 43 H91 M31 79 H91" fill="none" stroke="#ffffff" stroke-opacity="0.65" stroke-width="3.2"/>
  <circle cx="61" cy="61" r="37" fill="none" stroke="{OUTLINE}" stroke-width="6"/>
  <polygon points="73,63 108,77 92,84 85,100" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_first_thumb() -> str:
    defs = common_defs()
    body = f"""  <rect x="18" y="28" width="92" height="72" rx="11" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="27" y="37" width="74" height="54" rx="5" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="82" cy="51" r="8.5" fill="#fff366" stroke="{OUTLINE}" stroke-width="3"/>
  <polygon points="29,89 52,58 75,89" fill="url(#green)" stroke="{OUTLINE}" stroke-width="3.5" stroke-linejoin="round"/>
  <polygon points="58,89 77,67 99,89" fill="#209c2b" stroke="{OUTLINE}" stroke-width="3.5" stroke-linejoin="round"/>
  <path d="{sparkle_path(99, 28, 9)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2.4"/>"""
    return svg_doc(body, defs)


def glyph_thumb_photographer() -> str:
    defs = common_defs()
    body = f"""  <path d="M44 31 L50 22 H78 L84 31 Z" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <rect x="20" y="31" width="88" height="66" rx="14" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="28" y="39" width="72" height="10" rx="5" fill="#ffffff" opacity="0.14"/>
  <circle cx="64" cy="66" r="22" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5"/>
  <circle cx="64" cy="66" r="15" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="58" cy="60" r="4.5" fill="#ffffff" opacity="0.85"/>
  <rect x="84" y="40" width="14" height="9" rx="3" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3"/>
  <path d="{sparkle_path(96, 25, 9)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2.4"/>"""
    return svg_doc(body, defs)


def glyph_idea_approved() -> str:
    defs = common_defs()
    body = f"""  <path d="M64 16 V22 M31 30 L36 35 M97 30 L92 35 M20 56 H27 M101 56 H108"
        stroke="url(#goldBright)" stroke-width="5.5" stroke-linecap="round"/>
  <path d="M64 26 C46 26 35 39 35 55 C35 66 42 74 47 80 C50 84 51 88 51 92 H77 C77 88 78 84 81 80 C86 74 93 66 93 55 C93 39 82 26 64 26 Z"
        fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <path d="M46 49 C47 39 54 33 62 33" fill="none" stroke="#ffffff" stroke-opacity="0.65" stroke-width="4.5" stroke-linecap="round"/>
  <rect x="49" y="92" width="30" height="10" rx="4" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <rect x="53" y="102" width="22" height="8" rx="4" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="91" cy="88" r="17" fill="url(#green)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M82 88 L88 94 L100 81" fill="none" stroke="#ffffff" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_first_pmod() -> str:
    defs = common_defs()
    body = f"""  <path d="M24 38 H43 C43 31 53 31 53 38 H68 V54 C76 54 76 66 68 66 V84 H24 Z"
        fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M64 46 H102 V92 H58 V74 C66 74 66 62 58 62 V46 Z"
        fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M31 44 H58" stroke="#ffffff" stroke-opacity="0.45" stroke-width="3.5" stroke-linecap="round"/>
  <path d="{sparkle_path(86, 29, 10)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="2.6"/>"""
    return svg_doc(body, defs)


def glyph_pmod_explorer() -> str:
    defs = common_defs()
    body = f"""  <circle cx="58" cy="58" r="32" fill="url(#blue)" stroke="{OUTLINE}" stroke-width="6"/>
  <circle cx="58" cy="58" r="23" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="3.5"/>
  <polygon points="58,34 65,55 58,61 51,55" fill="url(#red)" stroke="{OUTLINE}" stroke-width="2.8" stroke-linejoin="round"/>
  <polygon points="58,82 65,61 58,55 51,61" fill="url(#silver)" stroke="{OUTLINE}" stroke-width="2.8" stroke-linejoin="round"/>
  <circle cx="58" cy="58" r="5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="2.5"/>
  <path d="M81 81 L104 104" stroke="{OUTLINE}" stroke-width="14" stroke-linecap="round"/>
  <path d="M81 81 L104 104" stroke="url(#gold)" stroke-width="7.5" stroke-linecap="round"/>"""
    return svg_doc(body, defs)


def glyph_comment_card_creator() -> str:
    defs = common_defs()
    body = f"""  <rect x="18" y="30" width="92" height="62" rx="14" fill="url(#purple)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="26" y="38" width="76" height="46" rx="9" fill="#23193b" opacity="0.55"/>
  <rect x="29" y="45" width="22" height="22" rx="6" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4"/>
  <rect x="57" y="47" width="38" height="8" rx="4" fill="#ffffff"/>
  <rect x="57" y="61" width="28" height="7" rx="3.5" fill="url(#cyan)"/>
  <path d="M74 96 L99 66 L108 74 L83 104 L70 107 Z" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_collab_member() -> str:
    defs = common_defs()
    body = f"""  <circle cx="38" cy="47" r="12.5" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M20 84 C20 68 56 68 56 84 Z" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <circle cx="90" cy="47" r="12.5" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M72 84 C72 68 108 68 108 84 Z" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <circle cx="64" cy="41" r="15" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <path d="M40 88 C40 67 88 67 88 88 Z" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <polygon points="{star_poly(64, 96, 12, 5.2)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3.2"/>"""
    return svg_doc(body, defs)


def glyph_community_sharer() -> str:
    defs = common_defs()
    body = f"""  <rect x="26" y="54" width="76" height="50" rx="10" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="22" y="45" width="84" height="16" rx="6" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="57" y="45" width="14" height="59" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="4"/>
  <path d="M64 16 L84 36 H72 V53 H56 V36 H44 Z" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <path d="{sparkle_path(30, 29, 7)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2"/>
  <path d="{sparkle_path(99, 29, 7)}" fill="#b8ffff" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_cloud_backup() -> str:
    defs = common_defs()
    body = f"""  <path d="M36 84 H94 C104 84 111 76 111 66 C111 57 104 49 95 49 C93 33 79 22 63 22 C47 22 34 33 32 48 C23 49 17 57 17 66 C17 76 25 84 36 84 Z"
        fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <path d="M37 46 C42 35 52 29 63 29" fill="none" stroke="#ffffff" stroke-opacity="0.55" stroke-width="4.5" stroke-linecap="round"/>
  <path d="M64 56 L86 64 V79 C86 93 76 103 64 108 C52 103 42 93 42 79 V64 Z"
        fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M55 81 L62 88 L75 73" fill="none" stroke="#ffffff" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_profile_stylist() -> str:
    defs = common_defs()
    body = f"""  <rect x="20" y="26" width="88" height="76" rx="14" fill="url(#blue)" stroke="{OUTLINE}" stroke-width="6"/>
  <rect x="28" y="34" width="72" height="24" rx="7" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="3.5"/>
  <circle cx="44" cy="59" r="14" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <rect x="64" y="65" width="30" height="7" rx="3.5" fill="#ffffff"/>
  <rect x="64" y="77" width="22" height="7" rx="3.5" fill="url(#cyan)"/>
  <circle cx="92" cy="36" r="7" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3.5"/>
  <path d="M97 36 V20 L108 23 V29 L97 26" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_role_vip() -> str:
    defs = common_defs()
    body = f"""  <polygon points="36,30 92,30 109,54 64,104 19,54" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <polygon points="48,30 80,30 86,54 64,104 42,54" fill="#ff99ce" opacity="0.5"/>
  <path d="M21 54 H107" stroke="{OUTLINE}" stroke-width="4"/>
  <polygon points="48,30 64,54 80,30" fill="#ffffff" opacity="0.48"/>
  <path d="{sparkle_path(96, 26, 9)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="2.4"/>
  <path d="{sparkle_path(28, 30, 6)}" fill="#ffffff" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_role_mod() -> str:
    defs = common_defs()
    body = f"""  <path d="M64 18 L102 32 V63 C102 87 86 102 64 111 C42 102 26 87 26 63 V32 Z"
        fill="url(#blue)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <path d="M64 26 L94 37 V62 C94 82 81 94 64 102 C47 94 34 82 34 62 V37 Z"
        fill="none" stroke="url(#goldBright)" stroke-width="3.5"/>
  <polygon points="{star_poly(64, 62, 21, 9.5)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_hidden_paimon() -> str:
    defs = common_defs()
    body = f"""  <circle cx="64" cy="60" r="31" fill="#fff0d9" stroke="{OUTLINE}" stroke-width="5.5"/>
  <path d="M31 58 C31 35 45 24 64 24 C83 24 97 35 97 58 C91 48 82 44 74 44 C68 50 58 50 52 44 C44 44 37 49 31 58 Z"
        fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <ellipse cx="52" cy="62" rx="5.5" ry="7.5" fill="#2c3a7a"/>
  <ellipse cx="76" cy="62" rx="5.5" ry="7.5" fill="#2c3a7a"/>
  <circle cx="50.5" cy="59.5" r="2.2" fill="#ffffff"/>
  <circle cx="74.5" cy="59.5" r="2.2" fill="#ffffff"/>
  <polygon points="{star_poly(88, 31, 11, 4.8)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3"/>
  <rect x="18" y="79" width="92" height="24" rx="8" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <circle cx="42" cy="79" r="6" fill="#fff0d9" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="86" cy="79" r="6" fill="#fff0d9" stroke="{OUTLINE}" stroke-width="4"/>"""
    return svg_doc(body, defs)


def glyph_pet_best_friend() -> str:
    defs = common_defs()
    body = f"""  <ellipse cx="36" cy="46" rx="9" ry="12" transform="rotate(-18 36 46)" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5"/>
  <ellipse cx="55" cy="34" rx="9" ry="12" transform="rotate(-5 55 34)" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5"/>
  <ellipse cx="75" cy="34" rx="9" ry="12" transform="rotate(6 75 34)" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5"/>
  <ellipse cx="93" cy="47" rx="9" ry="12" transform="rotate(20 93 47)" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M36 79 C34 62 48 53 64 53 C80 53 94 62 92 79 C91 92 80 98 64 96 C48 98 37 92 36 79 Z"
        fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M88 73 C88 66 98 66 98 73 C98 66 108 66 108 73 C108 82 98 89 98 89 C98 89 88 82 88 73 Z"
        fill="url(#pink)" stroke="{OUTLINE}" stroke-width="4" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_paidraw_artist() -> str:
    defs = common_defs()
    body = f"""  <path d="M58 24 C32 24 18 43 18 65 C18 89 37 104 64 104 C81 104 92 94 89 83 C87 76 80 75 82 68 C84 62 96 63 102 55 C109 45 94 24 58 24 Z"
        fill="url(#wood)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <circle cx="43" cy="82" r="8.5" fill="#23193b" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="41" cy="52" r="7.5" fill="url(#red)" stroke="{OUTLINE}" stroke-width="3.2"/>
  <circle cx="58" cy="40" r="7.5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="3.2"/>
  <circle cx="78" cy="43" r="7.5" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="3.2"/>
  <circle cx="67" cy="84" r="7" fill="url(#green)" stroke="{OUTLINE}" stroke-width="3.2"/>
  <path d="M68 78 L102 30 L110 36 L76 84 Z" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>
  <path d="M62 88 C62 80 68 76 74 82 C75 88 68 92 62 88 Z" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="3.5"/>"""
    return svg_doc(body, defs)


def glyph_collab_editor_session() -> str:
    defs = common_defs()
    body = f"""  <rect x="26" y="34" width="38" height="38" rx="7" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="64" y="54" width="38" height="38" rx="7" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="46" y="48" width="26" height="26" rx="5" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <polygon points="22,22 46,32 34,37 29,49" fill="#ffffff" stroke="{OUTLINE}" stroke-width="4" stroke-linejoin="round"/>
  <polygon points="106,104 82,94 94,89 99,77" fill="#ffe875" stroke="{OUTLINE}" stroke-width="4" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_golden_best_run() -> str:
    defs = common_defs()
    body = f"""  <path d="M40 54 C24 44 15 31 17 22 C29 27 39 35 46 44 Z" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <path d="M88 54 C104 44 113 31 111 22 C99 27 89 35 82 44 Z" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <polygon points="{star_poly(64, 57, 37, 17)}" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <rect x="29" y="82" width="70" height="24" rx="8" fill="url(#dark)" stroke="{OUTLINE}" stroke-width="5"/>
  <text x="64" y="99.5" text-anchor="middle" font-family="DejaVu Sans, Arial, sans-serif" font-weight="900" font-size="16" fill="#ffe875">100%</text>"""
    return svg_doc(body, defs)


def glyph_paimon_shopper() -> str:
    defs = common_defs()
    body = f"""  <path d="M46 42 V32 C46 21 54 16 64 16 C74 16 82 21 82 32 V42" fill="none" stroke="{OUTLINE}" stroke-width="11" stroke-linecap="round"/>
  <path d="M46 42 V32 C46 21 54 16 64 16 C74 16 82 21 82 32 V42" fill="none" stroke="url(#goldBright)" stroke-width="5.5" stroke-linecap="round"/>
  <path d="M26 42 H102 L97 104 H31 Z" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="6" stroke-linejoin="round"/>
  <path d="M27 42 H101 L99 56 H29 Z" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="4.5"/>
  <polygon points="{star_poly(64, 79, 17, 7.5)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4" stroke-linejoin="round"/>"""
    return svg_doc(body, defs)


def glyph_first_forum_post() -> str:
    defs = common_defs()
    body = f"""  <path d="M46 22 H98 C105 22 110 27 110 34 V62 C110 69 105 74 98 74 H92 V88 L76 74 H46 C39 74 34 69 34 62 V34 C34 27 39 22 46 22 Z"
        fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M28 42 H82 C89 42 94 47 94 54 V80 C94 87 89 92 82 92 H52 L34 106 V92 H28 C21 92 16 87 16 80 V54 C16 47 21 42 28 42 Z"
        fill="url(#silver)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <rect x="29" y="57" width="52" height="7" rx="3.5" fill="#2f80ed"/>
  <rect x="29" y="70" width="38" height="7" rx="3.5" fill="#5b6ea6"/>"""
    return svg_doc(body, defs)


def glyph_spooky_paimon() -> str:
    defs = common_defs()
    body = f"""  <ellipse cx="64" cy="76" rx="37" ry="28" fill="url(#orange)" stroke="{OUTLINE}" stroke-width="6"/>
  <ellipse cx="64" cy="76" rx="22" ry="28" fill="none" stroke="#8a3300" stroke-width="3.5"/>
  <polygon points="44,68 53,60 58,72" fill="#ffe875" stroke="{OUTLINE}" stroke-width="3" stroke-linejoin="round"/>
  <polygon points="84,68 75,60 70,72" fill="#ffe875" stroke="{OUTLINE}" stroke-width="3" stroke-linejoin="round"/>
  <path d="M45 84 Q64 96 83 84 L79 91 L72 88 L64 93 L56 88 L49 91 Z" fill="#ffe875" stroke="{OUTLINE}" stroke-width="3" stroke-linejoin="round"/>
  <path d="M26 52 Q64 44 102 52 Q64 59 26 52 Z" fill="url(#purple)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <path d="M43 49 L60 17 L73 25 L84 49 Z" fill="url(#purple)" stroke="{OUTLINE}" stroke-width="5" stroke-linejoin="round"/>
  <path d="M45 45 L83 45" stroke="url(#goldBright)" stroke-width="5"/>"""
    return svg_doc(body, defs)


def glyph_happy_new_year() -> str:
    defs = common_defs()
    body = f"""  <g stroke="{OUTLINE}" stroke-width="9" stroke-linecap="round">
    <path d="M64 20 V42"/><path d="M64 82 V104"/><path d="M22 62 H44"/><path d="M84 62 H106"/>
    <path d="M34 32 L49 47"/><path d="M79 77 L94 92"/><path d="M94 32 L79 47"/><path d="M49 77 L34 92"/>
  </g>
  <g stroke-width="4.5" stroke-linecap="round">
    <path d="M64 20 V42" stroke="#ffe875"/><path d="M64 82 V104" stroke="#33e6ff"/>
    <path d="M22 62 H44" stroke="#ff5ca8"/><path d="M84 62 H106" stroke="#ffe875"/>
    <path d="M34 32 L49 47" stroke="#33e6ff"/><path d="M79 77 L94 92" stroke="#ff5ca8"/>
    <path d="M94 32 L79 47" stroke="#c8ff8c"/><path d="M49 77 L34 92" stroke="#ffe875"/>
  </g>
  <polygon points="{star_poly(64, 62, 18, 8)}" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4.5" stroke-linejoin="round"/>
  <circle cx="29" cy="62" r="4" fill="#ff5ca8"/><circle cx="99" cy="62" r="4" fill="#ffe875"/>
  <circle cx="64" cy="20" r="4" fill="#ffe875"/><circle cx="64" cy="104" r="4" fill="#33e6ff"/>"""
    return svg_doc(body, defs)


def glyph_paimbnails_anniversary() -> str:
    defs = common_defs()
    body = f"""  <rect x="26" y="64" width="76" height="38" rx="9" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="5.5"/>
  <rect x="33" y="45" width="62" height="23" rx="7" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5"/>
  <path d="M33 52 Q42 60 51 52 Q60 60 69 52 Q78 60 87 52 L95 52 V45 H33 Z" fill="#ffffff" stroke="{OUTLINE}" stroke-width="3.5" stroke-linejoin="round"/>
  <rect x="59" y="29" width="10" height="17" rx="3" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="4"/>
  <path d="M64 14 C69 19 69 26 64 29 C59 26 59 19 64 14 Z" fill="#ffae19" stroke="{OUTLINE}" stroke-width="3.5"/>
  <path d="{sparkle_path(25, 34, 7)}" fill="#ffe875" stroke="{OUTLINE}" stroke-width="2"/>
  <path d="{sparkle_path(103, 36, 7)}" fill="#b8ffff" stroke="{OUTLINE}" stroke-width="2"/>"""
    return svg_doc(body, defs)


def glyph_april_fools() -> str:
    defs = common_defs()
    body = f"""  <path d="M46 66 C30 58 22 44 26 30 C36 33 44 43 52 54 Z" fill="url(#purple)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M82 66 C98 58 106 44 102 30 C92 33 84 43 76 54 Z" fill="url(#cyan)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <path d="M49 62 C49 41 56 26 64 20 C72 26 79 41 79 62 Z" fill="url(#gold)" stroke="{OUTLINE}" stroke-width="5.5" stroke-linejoin="round"/>
  <rect x="38" y="60" width="52" height="15" rx="7" fill="url(#pink)" stroke="{OUTLINE}" stroke-width="5"/>
  <circle cx="25" cy="29" r="7" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="103" cy="29" r="7" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4"/>
  <circle cx="64" cy="20" r="7.5" fill="url(#goldBright)" stroke="{OUTLINE}" stroke-width="4"/>
  <path d="M44 88 Q64 103 84 88" fill="none" stroke="{OUTLINE}" stroke-width="8" stroke-linecap="round"/>
  <path d="M44 88 Q64 103 84 88" fill="none" stroke="#ffffff" stroke-width="4" stroke-linecap="round"/>"""
    return svg_doc(body, defs)


def build_asset_specs() -> list[tuple[str, int, str]]:
    specs: list[tuple[str, int, str]] = [
        ("paim_hub_achievements", 128, make_trophy_svg(hub_style=True)),
        ("paim_ach_trophy", 160, make_trophy_svg(hub_style=False)),
        (
            "paim_ach_frame_common",
            160,
            make_frame_svg(
                [(0.0, "#a8d8ff"), (0.48, "#4b7bec"), (1.0, "#1e3799")],
                [(0.0, "#1c3354"), (1.0, "#0e1a2e")],
                "#88d4ff",
                "#d0e8ff",
                accent_style="studs",
            ),
        ),
        (
            "paim_ach_frame_rare",
            160,
            make_frame_svg(
                [(0.0, "#b8ffff"), (0.45, "#00b4d8"), (1.0, "#00509e")],
                [(0.0, "#103b5c"), (1.0, "#071b30")],
                "#4df0ff",
                "#7af5ff",
                accent_style="diamonds",
            ),
        ),
        (
            "paim_ach_frame_epic",
            160,
            make_frame_svg(
                [(0.0, "#ffdd75"), (0.42, "#b54dff"), (1.0, "#4c118f")],
                [(0.0, "#3a1659"), (1.0, "#1b082e")],
                "#ffd147",
                "#ffe066",
                accent_style="gems",
            ),
        ),
        (
            "paim_ach_frame_seasonal",
            160,
            make_frame_svg(
                [(0.0, "#ffe885"), (0.45, "#20c997"), (1.0, "#0a5c54")],
                [(0.0, "#114242"), (1.0, "#072024")],
                "#ffe066",
                "#fff099",
                accent_style="stars",
            ),
        ),
        (
            "paim_ach_frame_locked",
            160,
            make_frame_svg(
                [(0.0, "#757b8c"), (0.5, "#464b59"), (1.0, "#232630")],
                [(0.0, "#292d38"), (1.0, "#151821")],
                "#6d7487",
                "#676e80",
                accent_style="studs",
            ),
        ),
        ("paim_ach_lock", 64, make_lock_stamp_svg()),
        ("paim_ach_check", 64, make_check_stamp_svg()),
        ("paim_ach_secret", 160, glyph_secret()),
        ("paim_ach_snow_snow", 160, glyph_snow_snow()),
        ("paim_ach_join_discord", 160, glyph_join_discord()),
        ("paim_ach_follow_flozwer", 160, glyph_follow_flozwer()),
        ("paim_ach_visit_github", 160, glyph_visit_github()),
        ("paim_ach_visit_website", 160, glyph_visit_website()),
        ("paim_ach_first_thumb", 160, glyph_first_thumb()),
        ("paim_ach_thumb_photographer", 160, glyph_thumb_photographer()),
        ("paim_ach_idea_approved", 160, glyph_idea_approved()),
        ("paim_ach_first_pmod", 160, glyph_first_pmod()),
        ("paim_ach_pmod_explorer", 160, glyph_pmod_explorer()),
        ("paim_ach_comment_card_creator", 160, glyph_comment_card_creator()),
        ("paim_ach_collab_member", 160, glyph_collab_member()),
        ("paim_ach_community_sharer", 160, glyph_community_sharer()),
        ("paim_ach_cloud_backup", 160, glyph_cloud_backup()),
        ("paim_ach_profile_stylist", 160, glyph_profile_stylist()),
        ("paim_ach_role_vip", 160, glyph_role_vip()),
        ("paim_ach_role_mod", 160, glyph_role_mod()),
        ("paim_ach_hidden_paimon", 160, glyph_hidden_paimon()),
        ("paim_ach_pet_best_friend", 160, glyph_pet_best_friend()),
        ("paim_ach_paidraw_artist", 160, glyph_paidraw_artist()),
        ("paim_ach_collab_editor_session", 160, glyph_collab_editor_session()),
        ("paim_ach_golden_best_run", 160, glyph_golden_best_run()),
        ("paim_ach_paimon_shopper", 160, glyph_paimon_shopper()),
        ("paim_ach_first_forum_post", 160, glyph_first_forum_post()),
        ("paim_ach_spooky_paimon", 160, glyph_spooky_paimon()),
        ("paim_ach_happy_new_year", 160, glyph_happy_new_year()),
        ("paim_ach_paimbnails_anniversary", 160, glyph_paimbnails_anniversary()),
        ("paim_ach_april_fools", 160, glyph_april_fools()),
    ]
    return specs


def render_svg_to_png(svg_path: Path, png_path: Path, size: int) -> None:
    handle = Rsvg.Handle.new_from_file(str(svg_path))
    surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    ctx = cairo.Context(surface)
    viewport = Rsvg.Rectangle()
    viewport.x = 0.0
    viewport.y = 0.0
    viewport.width = float(size)
    viewport.height = float(size)
    handle.render_document(ctx, viewport)
    surface.write_to_png(str(png_path))


def build_preview_sheet(specs: list[tuple[str, int, str]], out_path: Path) -> None:
    from PIL import Image, ImageDraw

    cols = 8
    cell_w, cell_h = 148, 168
    pad = 16

    glyph_names = [
        name for name, _, _ in specs
        if name.startswith("paim_ach_") and not name.startswith("paim_ach_frame_")
        and name not in ("paim_ach_lock", "paim_ach_check", "paim_ach_trophy")
    ]
    total_rows = math.ceil(len(specs) / cols) + math.ceil(len(glyph_names) / cols) + 1
    sheet = Image.new("RGBA", (cols * cell_w + pad * 2, total_rows * cell_h + pad * 2), (32, 24, 28, 255))
    draw = ImageDraw.Draw(sheet)

    for idx, (name, _, _) in enumerate(specs):
        r, c = divmod(idx, cols)
        x = pad + c * cell_w
        y = pad + r * cell_h
        bg = (161, 88, 44, 255) if (r + c) % 2 == 0 else (194, 114, 62, 255)
        draw.rounded_rectangle((x + 4, y + 4, x + cell_w - 4, y + cell_h - 4), radius=10, fill=bg)
        im = Image.open(OUT_DIR / f"{name}.png").convert("RGBA")
        im.thumbnail((104, 104), Image.LANCZOS)
        sheet.alpha_composite(im, (x + (cell_w - im.width) // 2, y + 18 + (104 - im.height) // 2))
        short = name.replace("paim_ach_", "").replace("paim_hub_", "hub:")
        draw.text((x + 10, y + cell_h - 28), short[:19], fill=(255, 245, 225, 255))

    base_row = math.ceil(len(specs) / cols) + 1
    rarity_map = {
        "snow_snow": "seasonal", "spooky_paimon": "seasonal", "happy_new_year": "seasonal",
        "paimbnails_anniversary": "seasonal", "april_fools": "seasonal",
        "idea_approved": "epic", "role_vip": "epic", "role_mod": "epic",
        "thumb_photographer": "rare", "first_pmod": "rare", "collab_member": "rare",
        "hidden_paimon": "rare", "pet_best_friend": "rare", "collab_editor_session": "rare",
    }
    frames = {
        k: Image.open(OUT_DIR / f"paim_ach_frame_{k}.png").convert("RGBA")
        for k in ("common", "rare", "epic", "seasonal", "locked")
    }
    check = Image.open(OUT_DIR / "paim_ach_check.png").convert("RGBA").resize((36, 36), Image.LANCZOS)
    lock = Image.open(OUT_DIR / "paim_ach_lock.png").convert("RGBA").resize((36, 36), Image.LANCZOS)

    for idx, name in enumerate(glyph_names):
        short_id = name.replace("paim_ach_", "")
        r, c = divmod(idx, cols)
        x = pad + c * cell_w
        y = pad + (base_row + r) * cell_h
        bg = (161, 88, 44, 255) if (r + c) % 2 == 0 else (194, 114, 62, 255)
        draw.rounded_rectangle((x + 4, y + 4, x + cell_w - 4, y + cell_h - 4), radius=10, fill=bg)

        is_locked = short_id in ("secret", "april_fools", "cloud_backup")
        frame = frames["locked" if is_locked else rarity_map.get(short_id, "common")].resize((104, 104), Image.LANCZOS)
        glyph = Image.open(OUT_DIR / f"{name}.png").convert("RGBA").resize((74, 74), Image.LANCZOS)
        badge = Image.new("RGBA", (104, 104), (0, 0, 0, 0))
        badge.alpha_composite(frame, (0, 0))
        badge.alpha_composite(glyph, (15, 15))
        badge.alpha_composite(lock if is_locked else check, (66, 66))
        sheet.alpha_composite(badge, (x + (cell_w - 104) // 2, y + 18))
        draw.text((x + 10, y + cell_h - 28), f"[{short_id[:17]}]", fill=(255, 245, 225, 255))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path)
    print(f"wrote preview {out_path}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate custom Paimbnails achievement assets.")
    parser.add_argument("--preview", type=Path, default=None, help="Optional contact sheet PNG path")
    args = parser.parse_args()

    SVG_DIR.mkdir(parents=True, exist_ok=True)
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    specs = build_asset_specs()
    for name, px_size, svg_content in specs:
        svg_path = SVG_DIR / f"{name}.svg"
        png_path = OUT_DIR / f"{name}.png"
        svg_path.write_text(svg_content, encoding="utf-8")
        render_svg_to_png(svg_path, png_path, px_size)

    print(f"Generated {len(specs)} SVGs in {SVG_DIR.relative_to(ROOT)} and PNGs in {OUT_DIR.relative_to(ROOT)}")

    if args.preview:
        build_preview_sheet(specs, args.preview)


if __name__ == "__main__":
    main()
