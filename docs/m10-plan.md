# Milestone 10 plan: low-res textured surfaces

Goal: the city's surfaces textured with small original tiling textures,
the worst N0120 frame still under 33 ms (device worst before: 29 ms, the
adaptive distance holding the slow stretches at 28).

## Before (2026-12-02, `make bench`, device-fitted estimate)

| | worst | average |
|---|---|---|
| camcorder off | 27.1 ms (frame 4042) | 18.3 ms |
| camcorder on | 28.7 ms (4920; distance down to 60%) | 20.7 ms |

Stages, camcorder on, average: UP 0.20 / XF 4.46 / RA 6.90 / DE 0.19 /
FX 3.20 / PU 5.70. RAM 98,156 B static (budget 100 KiB), flash 545,364 B
binary (9 sectors).

## Design

**Textures** (`tools/gen-textures.py` -> `game/textures.[ch]`, const):
~28 textures drawn by code, all tileable (noise on a torus, patterns
that wrap): asphalt (+ cracked/patched), sidewalk slabs, pavers (two),
granite, dark granite, slate, concrete (+ grime), park concrete (+
grime), brick (+ grime), plywood ramp, planks, plate metal, painted
metal (yellow, red, blue), grass, earth, plaster, panels, stucco, leaves,
bark, glass, lane paint. 16x16 or 32x32, 4 bits a texel; patterns are
shared between textures that differ only in colour. Each has a 16-colour
palette built round its material's colour so the texture's average is
that colour: the flat colour drawn far away matches what's drawn near.
`--preview OUT.png` draws a sheet.

**RAM cache** (`game/texcache.c`): at start the texels are copied to RAM
and each texture gets 16 pre-darkened palettes (shade 0.2 .. 1.05 of
the base, RGB565). A textured pixel is a texel fetch and a palette load:
no per-pixel maths. Shading (sun, AO), grime (darker shade levels and
grime variants) and the flat far colour all come from the palettes.
**Fog:** textured triangles are only drawn nearer than the fog start
(texture distance = min(TEX_FAR, fog start)), so no textured pixel is
ever fogged and there are no fog palettes (they'd be 16x the RAM).

**Level pipeline** (`tools/gen-level.py`): every material (`MATS`) maps
to a texture for its top and its sides, so each collider type gets one
through its default material (box concrete, qp ramp/plywood, stairs
granite, building walls, rails painted metal, benches planks, ...); new
keys `tex=` / `sidetex=` override per item (`none`: flat). Planar UVs
per polygon, by its normal's dominant axis, anchored at the world origin
(coplanar neighbours line up; walls have v down so bricks run level),
at each texture's texels per metre; stored per corner in 1/16 texel,
reduced to the texture's period. Per triangle: texture index and shade
level (lit baked colour / texture average). Far (LOD) meshes get none.

**Rasteriser** (`game/render/raster.c`):
- `mesh_t` gets `tmat` (texture, shade per triangle) and `uv`.
- `r_camera_t.tex_far`: textured within this view depth; beyond it a
  triangle takes its flat baked colour (as now: the average).
- Affine mapping, as the decals: u|v packed in 32 bits, stepped per
  pixel, wrapped to the texture; texel fetched only when the depth test
  passes.
- Subdivision in clip space before clipping, per edge so neighbours split
  shared edges identically (no cracks): an edge is split if it crosses
  `tex_far` (at it), or if its affine error (screen length x depth
  change / 2 x depth sum) is over ~2 px (at the geometric mean depth,
  which evens out ground running away from the camera). At most 3 levels;
  none when the queue is nearly full. Edges wholly beyond `tex_far` are
  never split.
- Textured screen triangles use the normal queue (submission order, same
  image for every band height); their UVs and palette sit in a side array
  (`R_MAX_TEX_TRIS`); when it's full they're drawn flat.
- Stats for the bench: textured fills, rows, pixels, extra sub-triangles.

**Frame time:** bench model gets textured terms (estimated from
instruction counts, scaled like the device fit; refit from the
calculator's FLY-THROUGH TEST). The adaptive distance also scales
`tex_far`. Levers if over: TEX_FAR, subdivision error/depth, 16x16
instead of 32x32, textured rows sharing work.

**Lab** stays untextured (physics goldens, bench calibration unchanged);
city goldens re-recorded and looked at.

## RAM and flash estimate

RAM: texels ~8 KB, palettes 28 x 16 x 16 x 2 B = 14 KB, side array ~6 KB:
~28 KB, so ~126 KB static. **The 100 KiB budget can't hold it;** raise it
to 128 KiB (window measured 149 KiB: 21 KiB margin). Flash: UVs + material
~14 B a near triangle (~11k): ~+150 KB, ~700 KB binary of the 1 MiB
budget.

## Steps

1. Texture generator + RAM cache + preview sheet.
2. Converter: materials -> textures, `tex=`/`sidetex=`, UVs, shade; tests.
3. Rasteriser: textured fill, side array, subdivision; unit tests (same
   image any band height; no cracks across a subdivided shared edge;
   tex_far 0 = old image).
4. Game: tex_far from tuning + adaptive reach; perf readout.
5. Bench terms; measure; tune to stay under 33 ms; goldens; NOTES.

## As built (2026-12-02): what changed from the plan

- **Subdivision:** per-edge splits (at tex_far, or where the affine error
  passed 2 px) were tried first: correct and crack-free, but they put
  pieces side by side, multiplying rows, which the calculator charges
  ~1.3 us each: worst frame 41.9 ms (2,076 pieces from 163 triangles).
  Replaced by **slabs**: every textured triangle is cut by the global
  planes w = tex_far / 3^k (R_TEX_SLAB 3), crossings worked out from a
  fixed end of each edge, so neighbours still meet exactly.
- **Per-row perspective:** u and v are worked out perspective-correct at
  each row's two ends (3 reciprocals a row) and stepped affinely between
  them. On level ground a row has one depth, so floors are exact (the
  slate joints zig-zagged at every slab ratio tried before this); along a
  wall the slabs bound the warp. Still no per-pixel maths.
- 29 textures (25 palettes), side array 384 entries, RAM budget 128 KiB.
