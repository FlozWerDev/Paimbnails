"""Generates one icon per PaiForge block: resources/paim_blk_<kind>.png ('.' becomes '_').

The drawings live in tools/block_icons/<category>.py; each module exports ICONS, a dict from
block kind (e.g. "data.set_var", or "special.slider" for the Settings items) to a function
that draws on a 256-unit canvas. common.py holds the shared motifs and badges.

The palette draws these at about 11 points, so the files are 96 px.

Run from the repo root:
    python tools/gen_block_icons.py                      # every icon
    python tools/gen_block_icons.py data text            # only these modules
    python tools/gen_block_icons.py --preview out.png    # also write a contact sheet
    python tools/gen_block_icons.py --no-write --preview out.png
"""
import importlib
import multiprocessing
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PKG = os.path.join(HERE, "block_icons")
sys.path.insert(0, PKG)
sys.path.insert(0, HERE)

from PIL import Image, ImageDraw  # noqa: E402

OUT_PX = 96
MODULES = ("events", "scene", "sensor", "ui_visual_audio", "control_logic", "math_color",
           "text_paimon", "data")


def load(names):
    icons = []
    for name in names:
        if not os.path.exists(os.path.join(PKG, f"{name}.py")):
            continue
        mod = importlib.import_module(name)
        icons.extend((name, kind) for kind in mod.ICONS)
    return icons


def file_name(kind):
    return f"paim_blk_{kind.replace('.', '_')}.png"


def render_one(job):
    module, kind, write = job
    from common import OUT, canvas
    fn = importlib.import_module(module).ICONS[kind]
    img = canvas()
    fn(img)
    img = img.resize((OUT_PX, OUT_PX), Image.LANCZOS)
    if write:
        img.save(os.path.join(OUT, file_name(kind)), optimize=True)
    return kind, img.tobytes()


def preview(images, path):
    """Contact sheet on the palette row color: large and roughly in-game size."""
    cols = 10
    cell = 120
    rows = (len(images) + cols - 1) // cols
    sheet = Image.new("RGBA", (cols * cell, rows * cell), (92, 84, 60, 255))
    d = ImageDraw.Draw(sheet)
    for i, (kind, im) in enumerate(images):
        x, y = (i % cols) * cell, (i // cols) * cell
        sheet.alpha_composite(im.resize((84, 84), Image.LANCZOS), (x + 4, y + 4))
        sheet.alpha_composite(im.resize((24, 24), Image.LANCZOS), (x + 92, y + 4))
        d.text((x + 4, y + 92), kind.split(".", 1)[-1][:19], fill=(255, 255, 255, 255))
        d.text((x + 4, y + 104), kind.split(".", 1)[0][:19], fill=(200, 200, 170, 255))
    sheet.save(path)
    print("wrote", path)


if __name__ == "__main__":
    args = sys.argv[1:]
    preview_path = None
    if "--preview" in args:
        i = args.index("--preview")
        preview_path = args[i + 1]
        del args[i:i + 2]
    write = "--no-write" not in args
    args = [a for a in args if a != "--no-write"]
    jobs = [(m, k, write) for m, k in load(args or MODULES)]
    with multiprocessing.Pool() as pool:
        results = pool.map(render_one, jobs)
    images = [(k, Image.frombytes("RGBA", (OUT_PX, OUT_PX), b)) for k, b in results]
    print(f"{'wrote' if write else 'rendered'} {len(images)} icons")
    if preview_path:
        preview(images, preview_path)
