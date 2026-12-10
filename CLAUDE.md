# CLAUDE.md

A game shipped as a NumWorks external app (`.nwa`), written in C against EADK,
for the **NumWorks N0120**. A desktop (SDL2) build of the same code exists so
the game can be run, replayed and screenshotted without a calculator.

## Commands

Run from a POSIX shell (Git Bash on Windows). First build needs network:
`npx` fetches `nwlink@1.0.0`, and on Windows `tools/fetch-sdl2.sh` downloads
SDL2 into `third_party/` (checksum-pinned).

| Command        | Result |
|----------------|--------|
| `make device`  | `build/device/app.nwa`; also links `.elf`/`.bin` with nwlink's device linker script and enforces the RAM/flash budgets |
| `make desktop` | `build/desktop/game(.exe)` |
| `make test`    | layering checks, converter tests, unit tests (`tests/`), bench, replay determinism + golden screenshots, all at once (`tools/run-tests.py`) |
| `make golden`  | re-record `tests/golden/` after an intended rendering change |
| `make all`     | all of the above. **Run before calling any change done** (and before commits and merges). |
| `make quick`   | while iterating: both builds, the unit tests, and only the replays (and converter tests) that the files changed since the last passing `quick`/`all` can affect (`tests/areas.txt`) |
| `make area AREA=spillway` | one area of `tests/areas.txt` on a preview bake (no shadows, occlusion, skylines or visibility; `build/area/`): its riders (unit tests), replays, the fly path's frames in it, its views and a top-down picture, PNGs in `build/area/out/`. Nothing compared to goldens |
| `make check-bake` | bake again from an emptied cache and compare with `game/level_data.c` (CI runs it first) |
| `make profile` | `make all` with every step timed; the slowest 10 (`build/profile.txt`) |
| `make run`     | install the `.nwa` on a calculator connected over USB |
| `make ram-report` | device RAM layout and the biggest RAM users, from the linker map (`build/device/app.map`) |
| `make bench` | frame-time benchmark: flies through the city, estimated worst N0120 frame, plus device RAM/flash |
| `make charsheet` | `docs/characters.png`: every character from the front, side and back, close up and at in-game size |

Everything runs on every core by default (`make` adds `-j$(nproc)`; the
bake and the test runner use them all: `BAKE_JOBS`, `TEST_JOBS`). The
level bake keeps its dear results in `build/bake-cache/`, each under a
hash of exactly what it read (`tools/gen-level.py`, "the bake cache"), so
an edit re-bakes only round it; `make all` re-bakes a random 5% of what
came from the cache and fails on any difference. `BAKE_CACHE=off` bakes
without it; deleting the directory is always safe.

Toolchain on this machine (scoop): `arm-none-eabi-gcc` 15.2, MinGW-w64 `gcc`
16.2, Node 26, GNU make 4.4.

## Architecture

```
game/            all game code; platform-independent C11
  game.h         the only interface backends call: game_init/update/render
  game.c         state machine (title, play, pause menu, challenge cards,
                 fly-through benchmark), scene drawing, HUD, debug readout
  level.h        level data types; level_data.c is generated from
                 levels/*.lvl by tools/gen-level.py (don't edit), which
                 also bakes colour: occlusion, tint, wear, sun and
                 shadows (small casters' ground shadows as shadow
                 decals, lvl_shadow_t; levels/README), LOD levels
                 per object (full, simplified, box) in groups per
                 chunk and size, and the skyline panoramas
  park.c         collision over the current level: exact colliders (box,
                 slope, quarter pipe, bowl corner, pipe, loop, sweep:
                 a section along a path of straights and arcs), grind
                 segments, all looked up through the level's coarse
                 grid; tunnels (underground pipes: no ground inside,
                 park_underground)
  skyline.c      the far field: per screen column, the level's baked
                 360° panoramas (lvl_skyline_t: building tops and
                 hills, near and far layer) blended by distance with
                 parallax, handed to the rasteriser as part of the sky
  perf.c         frame time by stage (readout, fly-through report)
  challenge.c    gaps and challenge goals, checked each tick (lifts and
                 teleports are in game.c)
  strike.c       ALI STRIKE easter egg: a skydiver (k_skydiver, on the
                 rig) falls next to the rider every 2-5 min of free
                 skate (own seeded rng); flat in-view spot, shadow,
                 impact (shake, camfx_glitch, HUD), outline decal for
                 60 s, ALI GAP; always on (no option)
  save.c         save record (versioned, CRC) via platform_save_read/write
  tuning.h       every physics and camera tuning constant
  skater.c       board physics: push, carve, powerslide, friction, riding
                 the surfaces, pumping (2), pop, air, landing
                 quality; grind lock-on and riding, manuals, balance
                 meter, bails (tumble, loose board, respawn at the last
                 safe spot)
  flick.c        number pad as a trick stick: history ring + gesture match
  tricks.c       trick table (flicks, grabs, grinds, manuals), board
                 flip/spin + catch, combos across airs/grinds/manuals, score
  rig.c          rider skeleton: const poses + push keyframes, cross-fade,
                 two-bone IK, board held in the grabbing hand; poses
                 fitted to each character's bone lengths (rig_body_t)
  character.h    a pickable rider; characters.[ch] is the table,
                 generated by tools/gen-characters.py (don't edit):
                 part meshes (colours, sizes, hair, hats baked in),
                 shirt-art and face textures, quirks (rider_t in
                 skater.h: stat modifiers and a random event; neutral
                 with QUIRKS OFF); chosen on the title's CHARACTERS screen,
                 saved in save_t.options
  camera.c       chase camera, kept out of geometry
  camcorder.c    optional camcorder post-filter, fused into the 2x
                 scale-up (present.c): horizontal softening (packed
                 RGB565 averages with the left/right neighbours),
                 grain (noise table), vignette,
                 colour grade (per-level channel tables), chromatic
                 aberration (red/blue offset sideways, growing to
                 the edges, VHS_CHROMA), scanlines;
                 tracking wobble before the HUD (whole rows sideways
                 only); HUD pixels are masked, left crisp; pause-menu
                 option, on by default, saved
  present.c      2x scale-up of each band (+ the filter) into a 5-row
                 buffer, one platform push per 5 rows
  render/        software 3D: math3d (vec/mat4), raster (clip, queue,
                 banded fill, z-buffer, fog; flat, or Gouraud for meshes
                 with per-corner colours; textured surfaces nearer than
                 tex_far: cut into slabs by constant-depth planes, u/v
                 perspective-correct at row ends and affine along rows,
                 a mip level per row from its texel density, a texel +
                 palette load a pixel, never fogged; lens flares
                 (r_flare) added per band last; LOD cross-fades as a
                 complementary 4x4 ordered dither (r_set_dither); the
                 fog's end dithers onto the skyline (r_set_skyline,
                 drawn with the sky); decals:
                 textured quads, affine, filled after each band's
                 triangles, no z write),
                 mesh.h, surface.h (a band of the screen), text (3x5
                 debug font)
  meshes.c       const meshes, generated by tools/gen-meshes.py (don't edit;
                 the riders are characters.c)
  decals.[ch]    decal textures (<= 32x32, 4-bit palette indices) and
                 palettes, drawn by tools/gen-decals.py (don't edit);
                 placed by `decal` lines in the levels: posters,
                 stains, cracks, wax (graffiti is in the wall textures)
  textures.[ch]  surface textures (29, 16x16/32x32, 4-bit, 25 palettes)
                 + 13 graffiti variants of wall textures (up to 64x64,
                 sharing the wall's palette), each with box-filtered mip
                 levels down to 4 and a 2x2 average; drawn by
                 tools/gen-textures.py (don't edit); level meshes name
                 them per triangle (mesh_t.tmat, uv); `graffiti` lines
                 put a variant on one cell of a wall's texture grid
  texcache.c     copies the plain textures (with mips) to RAM, leaves
                 the graffiti in flash, pre-darkens each palette to 16
                 shade levels, for the rasteriser
platform/
  platform.h     the contract game/ may include: FB_W×FB_H, color_t (RGB565),
                 buttons_t, TICK_HZ/RENDER_HZ, present_scaled (rows already
                 2x), perf clock, RAM info
  eadk/          calculator backend: main(), keyboard, display push, timing
  sdl/           desktop backend: window, keyboard, replay, record, screenshots
levels/          level sources (format: levels/README.md): lab.lvl (the
                 test park all physics tests and old replays use),
                 city.lvl (the game's world, its storm drain: a tube
                 sweep from the drain yard's funnel, with its own
                 visibility rows, level.h pvs_under, to the valley's head;
                 the spillway valley: a channel sweep, 320 m down to
                 a bowl)
tests/           host unit tests, replays/*.txt, golden/ screenshots,
                 areas.txt (the level's areas: rect, unit tests,
                 replays, views; make quick and make area read it),
                 bench.c (frame-time estimate, fitted to the calculator),
                 charsheet.c (the character sheet)
tools/           build helper scripts, gen-level.py (+ its tests;
                 chunk visibility through the host tool pvs.c; materials
                 -> textures, planar UVs, shade levels),
                 gen-decals.py (decal art; --preview OUT.png for a sheet),
                 gen-textures.py (surface textures; --preview OUT.png),
                 gen-characters.py (the riders: a data table; --preview
                 OUT.png for their textures),
                 montage.py (tile screenshots into one sheet),
                 run-tests.py (make test/quick/golden/area),
                 profile-report.py + time-shell.sh (make profile)
assets/          icon.png (55×56) and other original assets
```

- The backend owns `main()` and the frame loop. Each frame: (device: wait
  for vblank) → read buttons → `game_update(held)` × `TICKS_PER_FRAME`
  → `game_render()`.
- **There is no framebuffer on the calculator.** `game_render` queues the
  scene's triangles (`r_draw`), then `r_render` rasterises the screen in
  bands of `band_h` rows into a band-sized colour buffer and z-buffer; each
  band gets its overlay, is scaled 2x (`game/present.c`) and goes straight
  out through `platform_present_scaled(y, h, px)`, 5 rows at a time.
  Anything drawn on screen (HUD, text) must be drawn per band onto a
  `surface_t` (through text.c, which marks the filter's mask). The image is
  the same for any band height (unit-tested). The desktop backend
  assembles the pushes into a frame for screenshots (1x: the first panel
  row and column of each pixel).
- Render at **160×120 RGB565**; the game scales **2×** to the 320×240
  panel itself, so the desktop shows exactly what the calculator shows.
- `game/` never includes `eadk.h`, `SDL.h` or anything under
  `platform/{eadk,sdl}/`, and never calls `eadk_*`/`SDL_*`.
  `make test` greps for this and fails.
- Fixed step: `game_update` is one physics tick at `TICK_HZ` (60); the
  screen renders at `RENDER_HZ` (30), so 2 ticks per frame. Desktop and
  replays always run exactly 2; the device catches up (up to
  `MAX_TICKS_PER_FRAME`) when a frame runs late. Tuning (`game/tuning.h`)
  is per second and never depends on the render rate. No wall-clock
  time and no RNG except from the seed passed to `game_init`, so replays are
  deterministic. The one clock, `platform_perf_micros()`, feeds only the debug
  readout and reads 0 in headless runs.
- Floats must give the same bits on every desktop (goldens): use
  `m_sinf`/`m_cosf` from `game/render/math3d.h`, not libm trig; the host
  build uses `-ffp-contract=off`.
- Frame time: `make test` runs `build/test/bench city` (and again with
  `--camcorder`, the filter on), an estimate of the
  worst N0120 frame from counted work (per-stage costs fitted to the
  calculator's own fly-through timings, `k_device` in `tests/bench.c`;
  refit them when the calculator's numbers move). On the calculator, the
  title menu's FLY-THROUGH TEST times the same path with the real clock:
  the ground truth. What's dear there is per triangle (setup per band,
  rows, transform), not per pixel.
- Saves: EADK has no storage API. On the calculator the save goes into
  Epsilon's file storage through the vendored community library
  NumWorks Extapp Storage (`platform/eadk/extapp_storage/`, unmodified;
  see its README) as two generation-numbered records, `skate.a.sav` and
  `skate.b.sav` (`platform/eadk/save_store.c`: only the older one is ever
  replaced). Every address the library uses is sanity-checked first; if
  the storage can't be found safely, saving is session-only and the title
  says so. Desktop writes `save.dat` (`--save`); replays never touch a
  file. The game's record (`game/save.c`) is versioned and CRC-checked: a
  missing or corrupt one loads fresh, one from a newer version loads
  fresh and is never overwritten.
- If the game needs a new capability (e.g. save data), add it to
  `platform/platform.h` and implement it in **both** backends.

## Checking your own rendering

```sh
# replay an input script headlessly (no window, no clock) and save screenshots:
# DIR/frame_NNNNNN.png (160x120) and DIR/frame_NNNNNN_2x.png (320x240)
build/desktop/game --replay tests/replays/ramp.txt --shot-every 15 \
    --out captures/ramp
# record a new script by playing (window; Esc stops and saves)
build/desktop/game --record captures/new.txt
```

Then view the PNGs (Read tool). `captures/` and `shots/` are gitignored.
Replays start at the title screen unless they say `start lab` (or
`--start LEVEL`): free skate in that level. Replays (and unit tests, bench)
run with the camcorder filter off, though the game defaults to it on
(`game_set_camcorder`); a replay turns it on through the pause menu
(`tests/replays/camcorder.txt`). Likewise replays, recordings, unit
tests and the bench ride with character quirks off (`game_set_quirks`;
the game defaults to on); a replay turns them on with UP on the
character screen or the pause menu's QUIRKS (`tests/replays/characters.txt`).
ALI STRIKE's clock is off in all of them too (`game_set_ali_strike`);
`strike` lines call one anyway (`tests/replays/ali_strike.txt`).
All physics replays use the lab.
Replay format (documented in `platform/sdl/replay.h`): one event per line,
`<frame> <KEY> down|up` (keys `LEFT UP DOWN RIGHT OK BACK SHIFT ALPHA EXE`
and `0`-`9`),
plus optional `seed N`, `<frame> strike` (an ALI STRIKE now; F8 on the
desktop) and `<frame> end`. A frame is a rendered frame (2 physics
ticks, 1/30 s). An event at frame N affects that frame's updates, so it
first shows in screenshot N+1. A replay always runs identically (default
seed 0). `--window` watches a replay instead. Commit replays that test
something to `tests/replays/`, add them to `REPLAYS` (Makefile) and to the
area they ride in (`tests/areas.txt`; a replay in no area runs in every
`make quick`), and likewise name a new level-specific unit test there.

`make test` runs each replay in `REPLAYS` (Makefile; `name:N` = a shot every
N frames) twice (it must give identical frames) and compares the shots
with `tests/golden/<name>/` by CRC (the game's `--hash`: no PNG is
written unless a replay differs; then its frames go to
`build/test/<name>/`). After an **intended** rendering change, run
`make golden`, look at the new PNGs, and commit them. Headless runs read a
zero clock, so the debug readout always shows `0.0` times in shots, and no
RAM line (desktop reports no RAM figures).

Desktop keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,
LCtrl = Alpha, Space = EXE, Esc = quit; number keys: keypad, top row, or
U I O / J K L / M , . (7 8 9 / 4 5 6 / 1 2 3) and N (0).

## Hardware limits (N0120)

Verified 2026-11-30 against nwlink 1.0.0 (`eadk.h`, its device linker
template) and Epsilon master `ea4d93b`
(`shared/ion/src/device/include/n0120/config/board.h`,
`shared/ion/src/device/userland/flash/userland_shared.ld`).

- **Display:** 320×240, RGB565 (`EADK_SCREEN_WIDTH/HEIGHT`). Correct.
- **CPU:** Cortex-M7 with a **single-precision** FPU (`-mfpu=fpv5-sp-d16`).
  Use `float`; `double` is emulated in software and slow.
- **Stack: 32 KiB**, but it is Epsilon's userland stack
  (`UserlandStackLength = 0x8000`), and Epsilon's frames are already on it when
  `main()` runs. The app's linker script reserves no stack of its own.
  **Correction:** don't treat 32 KiB as the app's. Keep big buffers static,
  avoid recursion and large locals.
- **RAM:** the app's `.data + .bss + heap` share one window whose bounds the
  firmware reports at install time (`externalAppsRAMStart/End`). It starts at
  Epsilon's app buffer and pools and runs up to the stack; SRAM is 256 KiB
  minus 4 KiB kernel and 32 KiB stack, less Epsilon's own static data. The exact
  size can't be derived offline. **Measured 2026-11-30 on a real N0120: the
  window is 149 KiB** (readout `RAM 31/149 KB`, i.e. 149–150 KiB). It
  depends on the Epsilon version, so re-read it after firmware updates.
  **Working budget: ≤ 128 KiB static (.data + .bss), enforced by
  `make device`** (`RAM_BUDGET_KB`; 100 KiB until milestone 10's
  textures, 2026-12-02).
  Checked 2026-11-30 against the linker map (`make ram-report`) and Epsilon's
  `userland_shared.ld` (the window is `_external_apps_RAM_start` ..
  `_heap_end`, which ends just under the userland stack): nwlink's script
  puts `.data`, `.bss` and `.heap` in that window and reserves no stack;
  nothing links `malloc`/`_sbrk`, so static data is all the RAM the app
  uses. The check measures `_heap_start - _data_section_start_ram` (padding
  and unnamed sections included). Static use is 130.2 KB (130,230 B,
  2026-12-10: the triangle queue 45 KB, the texture cache 25 KB; 842 B
  under the budget, so find RAM before adding any). The 128 KiB budget
  is deliberately below the measured window (~21 KiB margin) for other
  firmware versions. **To get the real window,** run the app
  on the calculator with the readout on (SHIFT): its `RAM a/b KB` line shows
  static / window. The installer links the `.nwa` with the firmware's real
  bounds, so `_heap_end` is real there. If static RAM exceeded the window,
  the install-time link would fail.
- **Flash:** external apps live between the end of Epsilon's userland code
  (64 KiB-aligned) and the end of the 4 MiB slot (less kernel, extra-data and
  persisting-bytes sectors). They are **shared by all installed apps** and
  allocated in 64 KiB sectors. The total is at most ~3.8 MiB minus Epsilon's
  size, so **2.5 MB is very likely too generous.** **Working budget: ≤ 1.5 MiB,
  enforced by `make device`** (`FLASH_BUDGET_KB`; 1 MiB until night mode,
  2026-12-04, raised after the owner reported plenty of flash free on
  their calculator). Raise it only after measuring on a real calculator.
- `nwlink nwa-elf/nwa-bin` link with placeholder bounds (8 MiB flash, 256 KiB
  RAM), so a successful link proves nothing about fitting. That is why the
  budget check exists.
- **No audio:** EADK has no sound API. Any audio would be desktop-only.

## Rules

- **Original work only:** the name, art and audio must be original. Nothing
  from existing games: no names, characters, sprites, music, levels or
  recognisable look. The sample's NumWorks icon has been replaced.
- **Every change must build for both targets:** run `make all` and make sure it
  passes, including the budget check and tests.
- **No malloc in the game loop.** `game/` uses static memory only (stricter;
  enforced by `make test`). Backends may allocate at startup, never per frame.
- Keep `game/` free of backend calls (see Architecture).
- **NOTES.md:** keep it short (progress and known issues) and update it at the
  end of every task.
