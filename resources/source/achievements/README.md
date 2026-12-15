# Paimbnails Achievement Assets

Editable SVG sources and generator script for the custom Paimbnails achievement
artwork stored in `resources/`:

- `resources/paim_hub_achievements.png` (128x128) — Paimon Hub "Achievements" card icon
- `resources/paim_ach_trophy.png` (160x160) — Header, profile chip & fallback trophy icon
- `resources/paim_ach_frame_{common,rare,epic,seasonal,locked}.png` (160x160) — Rarity & locked badge frames
- `resources/paim_ach_{lock,check}.png` (64x64) — Corner status stamps
- `resources/paim_ach_<id>.png` (160x160) — 29 unique achievement glyphs (28 catalog entries + `secret`)

## Regenerating

Requires Python 3 with `gi` (`Rsvg 2.0`) and `cairo` (`pycairo`), and optionally
Pillow from `.venv` for generating a contact-sheet preview:

```bash
python3 resources/source/achievements/gen_achievement_assets.py
```

With contact-sheet preview:

```bash
PYTHONPATH=$(echo .venv/lib/python*/site-packages) python3 resources/source/achievements/gen_achievement_assets.py --preview /tmp/achievements_preview.png
```

Only the rendered `resources/*.png` files are packaged by `mod.json`; this
`resources/source/achievements/` directory stays out of the `.geode` bundle.
