# Role badge sources

These SVGs are the editable sources for the 100x100 role badges stored directly
under `resources/`. The runtime loader (`src/features/badges/services/RoleBadges.cpp`)
picks the PNGs up by name, so replacing a PNG is enough to change a badge.

`paim_Admin`, `paim_Moderador`, `paim_Helper` and `paim_Idea` share one frame:
a rounded pointy-top hexagon with a gradient rim, a dark inner face, a thin
inner ring and a white or gold glyph with a dark outline. Each role keeps its
own hue (Admin red, Moderador blue, Helper green, Idea gold) so they stay
distinct at the 15-20 point size used in comments and profiles. `paim_Vip`
still uses the older octagon frame.

Regenerate a badge with ImageMagick from the repository root:

```powershell
magick -background none -density 384 resources/source/badges/paim_Helper.svg -resize 100x100 resources/paim_Helper.png
```

Any SVG rasterizer works (for example `@resvg/resvg-js`). The source directory
is not included in `mod.json`, so only the rendered PNGs are packaged.
