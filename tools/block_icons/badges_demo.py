"""Reference sheet of the shared badges on a neutral object (not shipped, not in MODULES).

Preview: python tools/gen_block_icons.py badges_demo --no-write --preview badges.png
"""
from common import *  # noqa: F401,F403


def _with(badge):
    def draw(img):
        box_var(img)
        badge(img)
    return draw


ICONS = {f"demo.{b.__name__}": _with(b) for b in (
    badge_plus, badge_minus, badge_x, badge_pencil, badge_eye, badge_check, badge_question,
    badge_gear, badge_reset, badge_arrow, badge_globe, badge_save)}
ICONS["demo.list_stack"] = lambda img: list_stack(img)
ICONS["demo.window"] = lambda img: window(img, (14, 14, 242, 200), CYAN)
ICONS["demo.screen"] = lambda img: screen(img)
ICONS["demo.card"] = lambda img: card(img)
ICONS["demo.bubble"] = lambda img: bubble(img)
ICONS["demo.dice"] = lambda img: dice(img, 128, 128, 100)
ICONS["demo.speaker"] = lambda img: speaker(img)
ICONS["demo.clock"] = lambda img: clock(img, 128, 128, 108)
ICONS["demo.toggle"] = lambda img: toggle(img)
ICONS["demo.slider"] = lambda img: slider(img)
ICONS["demo.wheel"] = lambda img: swatch_wheel(img, 128, 128, 108)
ICONS["demo.paimon"] = lambda img: paimon_face(img)
ICONS["demo.glyph"] = lambda img: text_glyph(img, "A+", 130, (128, 128))
