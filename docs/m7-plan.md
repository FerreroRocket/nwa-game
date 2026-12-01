# Milestone 7 plan: full park, scoring, challenges

## World (x east, z south, metres; ground y = 0)

```
  x: -250 ........ -60 | -40 ..... 40 | 40 ...... 110 | 110 ........ 190
     MEGA RAMP AREA      CITY PLAZA     ROAD            SKATEPARK
     (7c) roll-in,       (7a) tiers,    (7b) street,    (7b) bowls, half
     kicker, gap,        steps, rails,  curbs, kerbs    pipe, boxes,
     landing, giant QP,  benches, kerbs,                stairs, kickers,
     big bowl, lift      banks, big set                 rails
```
A west street joins the plaza to the mega area (7c). Buildings (tall solid
boxes) frame the plaza and line the streets, so it reads as a city spot.

## Level pipeline

- `levels/*.lvl`: one primitive per line, `kind key=value ...`, `#`
  comments. Primitives: `box` (flat top, optional grindable edges),
  `slope` (planar wedge: banks, kickers, hubbas, roll-ins), `qp` (quarter
  pipe facing n/s/e/w, transition radius R, height H; H < R = kicker or
  mini transition, H > R adds vert), `corner` (bowl corner: the same
  transition swept round a vertical axis, any quadrant), `stairs`
  (generates step boxes), `rail` (grind segment, may slope), `floor`
  (ground paint, non-colliding), `building`, decoration props, `spawn`,
  `marker`, `gap`, `zone` (draw distance), `lift`, `challenge`, `flypath`.
- `tools/gen-level.py` converts every level to `game/level_data.c`
  (static const, flash): colliders, grind segments (generated from edges
  marked grindable), a coarse collision grid (8 m cells listing the
  colliders and segments near them, sorted so lookups are order-stable),
  render chunks (16 m) of mesh pieces (<= 64 vertices each, own bounding
  sphere) plus LOD pieces, and the game data (spawns, gaps, challenges).
  `tools/test_gen_level.py` tests the converter (parsing, errors, grind
  edges, grid coverage, chunking, vertex limits).
- The old test park becomes `levels/lab.lvl` (same layout, drawing the
  old meshes). Every existing unit test and replay runs in it; replays
  say `start lab` to skip the title. Goal: the 14 existing goldens stay
  byte-identical, which proves the generic colliders reproduce the old
  hand-written ones exactly.

## Runtime

- `park.c` becomes generic over the current level: surface queries,
  walls, solidity, lip assist and grind segments all go through the grid,
  so cost depends on local density, not park size.
- Rendering: chunks culled as a whole (bounding sphere vs frustum and
  draw distance), then per piece; fog/draw distance per zone (city ~32 m;
  the mega ramp area further, drawing LOD pieces beyond the near range so
  the landing is visible from the top).
- Game flow (`game.c` state machine): title -> free skate -> pause
  (resume, restart, challenges, teleport (7c), quit). Challenge intro
  cards, world markers, timer, complete/failed cards.
- Scoring: existing combo (tricks x count; grinds and manuals extend it;
  a bail loses it). Session score, best combo.
- Challenges (10, in level data): score in time, trick at a spot (trick +
  gap), grind a rail end to end, minimum combo, clear a gap.
- Save: new `platform_save_read/write` in both backends; versioned,
  CRC-checked record; missing/corrupt -> defaults. Desktop: a file.
  **EADK 1.0.0 has no storage API** (only read-only external data), so on
  the calculator the save lasts for the session only until a storage API
  exists; the format and game side are ready for it.

## Frame time

- Device frame = push (~6.5 ms measured) + update + render. The renderer
  counts its work (vertices, triangles, pixels scanned/covered, bands) and
  the park counts collider tests; a cost model calibrated on the old park's
  N0120 measurement turns them into an estimated device time.
- `make bench` (and `make test`) flies a camera along the level's fly path
  through every area, reports the worst frame (estimated device ms, where),
  peak triangle queue, and RAM/flash from the device build. Fails over
  33 ms or on dropped triangles.
- On the calculator, the title menu's FLY-THROUGH runs the same path with
  the real clock and shows the worst frame: the ground truth.

## Phases (commit each; report worst frame, RAM, flash)

- 7a: pipeline, lab level, grid, chunks/culling, game flow, save, plaza,
  plaza challenges, bench, challenge replay.
- 7b: road + skatepark (bowls, half pipe, boxes, stairs, kickers, rails),
  its challenges.
- 7c: west street + mega ramp (LOD, zone fog), big bowl, lift, teleport,
  its challenges. In-air pitch follows the trajectory off kickers so
  landings on down-slopes work (vert airs unchanged).
- 7d (optional): full pipe, only if wall/ceiling riding is reliable.
