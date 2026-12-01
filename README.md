# Proto (working title)

A game for the NumWorks N0120 calculator, built as an external app (`.nwa`)
in C with EADK, with an SDL2 desktop build of the same code.

Runs on a real N0120 (installed from `build/device/app.nwa`). A skater
rides a small park (quarter pipe, box ledge, rail) with a chase camera,
drawn by the software 3D renderer in `game/render/`. Physics runs at
60 Hz, rendering at 30 fps.

- **OK** pushes (hold to keep pushing). **Left/Right** carve (spin in the
  air). **Down** brakes into a powerslide (the board swings square across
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
- **Combos** run across airs, grinds and manuals until you roll away.
- **Bails:** landing tilted, sideways, with the board not caught or still
  grabbed, losing your balance, or hitting a wall head-on. The combo is
  lost and you respawn after 1.5 s. **EXE** resets at once.
- **Shift** toggles a readout (ms per frame, split into render and
  display push; speed and state; keys held; triangles; band height; RAM
  on the calculator). **Alpha** cycles the render band height (8/15/20
  rows).

```sh
make device    # build/device/app.nwa: upload at https://my.numworks.com/apps
make run       # or install it over USB
make desktop   # build/desktop/game: play on PC
make test      # unit tests + replay/golden screenshot checks
make all       # everything; run before committing
```

## Desktop: play, record, replay

```sh
build/desktop/game                           # play in a window (Esc quits)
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

Needs `arm-none-eabi-gcc`, Node.js (for `nwlink`), a host `gcc`, and SDL2
(fetched automatically on Windows; `libsdl2-dev` / `brew install sdl2`
elsewhere). On WSL, install npm inside WSL (`sudo apt-get install npm`) so
the Windows `npx` isn't used. See `CLAUDE.md` for the architecture and
project rules.

Started from NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c)
(BSD licence, see `LICENSE`). NumWorks is a registered trademark.
