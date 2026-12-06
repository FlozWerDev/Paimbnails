# Progression art sources

`gen_progression_assets.py` renders every `paim_prog*.png` in `resources/` except
`paim_progGlow.png` (shared with the hidden Paimon effect and kept as is).

```bash
python resources/source/progression/gen_progression_assets.py   # needs Pillow + numpy
```

| Sprite | Use | Tint in game |
| --- | --- | --- |
| `paim_progMedal{Round,Shield,Hex,Star,Crown}` | tier medal rim | tier accent |
| `paim_progMedal*Face` | recessed medal face | darkened tier base |
| `paim_progMedal*Gloss` | sheen over the face | none |
| `paim_progBadge1..6` | badge frame per rarity | rarity colour |
| `paim_progBadgeFace` / `paim_progBadgeGloss` | badge well and sheen | category colour / none |
| `paim_progRing` | level ring (track and radial fill) | black / tier accent |
| `paim_progRays`, `paim_progSpark` | additive effects | tier or rarity colour |
| `paim_progBarTrack` | bar groove, 32x14 pt, 7 pt caps | none |
| `paim_progBarFill` | bar fill, same metrics | fill colour |
| `paim_progPill` | tabs, chips and filters, 24x12 pt, 5 pt caps | any |

Shapes are signed distance fields drawn at 4x and downsampled. Bodies are grey
with black outlines because `setColor()` multiplies: outlines stay black and
highlights keep their shape after tinting. The face, rim and gloss of a medal
are separate sprites so the number on the face stays readable on any tier.

The previous art and its generators were moved to
`recovered/20261203-progression-legacy/`.
