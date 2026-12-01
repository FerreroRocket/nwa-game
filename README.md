# Skate

A game for the NumWorks N0120 calculator, built as an external app (`.nwa`)
in C with EADK, with an SDL2 desktop build of the same code.

Runs on a real N0120 (installed from `build/device/app.nwa`). A skater
rides a city with a chase camera, drawn by the software 3D renderer in
`game/render/`: a plaza (tiers, stairs, handrails, hubba, banks, benches,
curbs), a street east to a skatepark (half pipe, two bowls, jumps, funbox,
stairs, rails) and a street west to a mega ramp (20 m tower, 18 m gap,
giant quarter pipe, a yellow line back to the lift) with a big bowl.
Each road climbs a hill; carry on straight off the top for a kicker
that drops you into the park or the mega area (PARK DROP, MEGA DROP).
Lamp posts and tree trunks are solid. Physics runs at 60 Hz,
rendering at 30 fps.

- **Title:** SKATE, CHALLENGES, FLY-THROUGH TEST (times every frame along
  a path through the city and shows the worst), EXIT. **Back** pauses:
  resume, restart, teleport to the top of the mega ramp, challenges,
  travel to an area, quit to the title.
- **Challenges:** 11, in all three areas (score in time, a trick at a
  spot, grind a rail end to end, a minimum combo, clear a gap). Pick one
  from the list, or use a floating diamond: riding through one only shows
  its name in a banner; stop inside it, or pause there and pick START
  CHALLENGE, to begin. Completed ones turn green and are saved, along
  with your best scores. The title screen's
  bottom line says where.
- **Saving on the calculator:** EADK has no storage API, so the game uses
  the community [NumWorks Extapp Storage](https://framagit.org/Yaya.Cout/numworks-extapp-storage)
  library (vendored in `platform/eadk/extapp_storage/`) to keep its save
  in the calculator's file storage, next to Python scripts, as
  `proto.a.sav` and `proto.b.sav` (two copies: a save only ever replaces
  the older one; named after the game's old working title, kept so
  existing saves still load). Checked on an N0120: the save survives turning the
  calculator off and on. It lives in Epsilon's RAM storage like scripts
  do, so a reset or a firmware update may clear it. If the storage can't
  be found safely (another model or firmware), the title says "NO
  STORAGE" and saves last until you leave the app. On the desktop the
  save is `save.dat` (`--save FILE`; replays never write one).

- **OK** pushes (hold to keep pushing). **Left/Right** carve; in the
  air they spin the body (FS/BS 180, 360, 540; land either way round).
  **Down** brakes into a powerslide (the board swings square across
  and skids to a stop).
- **Number pad = trick stick:** flick 2->8 ollie, 8->2 nollie, 2->7
  kickflip, 2->9 heelflip, 2->1 pop shove-it, 2->3 frontside shove-it,
  8->1 nollie kickflip, 8->3 nollie heelflip. A quicker flick pops
  higher; mirrored when riding fakie. Ride up the quarter pipe fast
  enough and you leave the coping.
- **Grabs:** in the air, hold 0 and press a direction (8 nose, 2 tail,
  6 indy, 4 melon, 9 mute, 1 stalefish). Let go before you land.
- **Grinds and slides:** come down on the rail or a ledge edge moving
  along it. Board in line = grind (hold 2 for a 5-0, 8 for a nosegrind,
  else 50-50); spun across it in the air = slide (2 for a lipslide, else
  boardslide). Left/Right keep the balance meter centred; flick to pop
  off, or roll off the end.
- **Manuals:** hold 2 (manual) or 8 (nose manual) on the ground, or land
  holding it. Left/Right balance; let go to finish, or flick out of it.
  The camera swings round to the side.
- **Bowls and half pipes:** push on the flat or roll in fast from the
  deck. Airs off the lip come back down into the transition (straight or
  at an angle), and landing back in pumps for you: a trick landed clean
  gains speed (a little more for a bigger trick) up to a top speed, an
  air with no trick loses a little. Ollie (flick) near the top of a wall
  going up for a higher air. Hold **Up** as you leave the lip (or just
  after) to air out onto the deck instead.
- **Flips:** grabbing in the air, **Up** starts a frontflip and **Down**
  a backflip; keep holding for a double, triple, ... Let go of the grab
  before landing, and land it round. The mega ramp's blue south lip is
  steeper: more air, room for a triple.
- **Combos** run across airs, grinds and manuals until you roll away.
- **Landing:** clean within about 30 degrees of upright and lined up,
  sketchy a bit beyond (or a flip only just round). **Bails:** landing
  tilted, sideways, with the board not caught or still grabbed, a flip
  well short, losing your balance, or hitting a wall, lamp post or tree
  head-on. The combo is
  lost and you respawn after 1.5 s. **EXE** resets at once.
- **Shift** toggles a readout (ms per frame, split into render and
  display push; speed and state; re-entry on/off, speed / top speed and
  the last auto-pump; keys held; triangles; band height; RAM on the
  calculator). **Alpha** cycles the render band height (8/15/20
  rows).

```sh
make device    # build/device/app.nwa: upload at https://my.numworks.com/apps
make run       # or install it over USB
make desktop   # build/desktop/game: play on PC
make test      # converter + unit tests (every challenge completed by a
               # scripted rider), frame-time estimate, replay/golden checks
make bench     # frame-time estimate for the city, plus device RAM/flash
make all       # everything; run before committing
```

## Desktop: play, record, replay

```sh
build/desktop/game                           # play in a window (Esc quits)
build/desktop/game --start city              # skip the title
build/desktop/game --record captures/me.txt  # play and save your inputs
# replay headlessly and save 160x120 + 320x240 PNGs every 30 frames
build/desktop/game --replay tests/replays/ramp.txt --shot-every 30 --out shots/
```

Keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,
LCtrl = Alpha, Space = EXE; number keys from the keypad, the top row, or
the letter grid U I O / J K L / M , . (= 7 8 9 / 4 5 6 / 1 2 3) with N = 0. Replays are plain text, one event per line:

```
seed 1
10 RIGHT down
40 RIGHT up
120 end
```

A frame is 1/30 s. The same replay always gives the same frames. `make test` compares the
screenshots of each replay in `tests/replays/` listed in the Makefile's
`REPLAYS` with `tests/golden/<name>/`. After an intended visual change, run
`make golden` and commit the new images. Meshes are generated: edit
`tools/gen-meshes.py`, then `python3 tools/gen-meshes.py > game/meshes.c`.
Levels are text in `levels/` (format: `levels/README.md`); `make`
converts them into `game/level_data.c`.

Needs `arm-none-eabi-gcc`, Node.js (for `nwlink`), a host `gcc`, and SDL2
(fetched automatically on Windows; `libsdl2-dev` / `brew install sdl2`
elsewhere). On WSL, install npm inside WSL (`sudo apt-get install npm`) so
the Windows `npx` isn't used. See `CLAUDE.md` for the architecture and
project rules.

Started from NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c)
(BSD licence, see `LICENSE`). NumWorks is a registered trademark.
