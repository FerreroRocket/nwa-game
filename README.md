# Proto (working title)

A game for the NumWorks N0120 calculator, built as an external app (`.nwa`)
in C with EADK, with an SDL2 desktop build of the same code.

Runs on a real N0120 (installed from `build/device/app.nwa`). There is no
game yet, only a test pattern with a dot you move with the arrow keys.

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
build/desktop/game --replay tests/replays/demo.txt --frames 120 \
    --shot-every 30 --out shots/
```

Keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,
LCtrl = Alpha, Space = EXE. Replays are plain text, one event per line:

```
seed 1
10 RIGHT down
40 RIGHT up
120 end
```

The same replay always gives the same frames. `make test` compares the demo
replay's screenshots with `tests/golden/demo/`. After an intended visual
change, run `make golden` and commit the new images.

Needs `arm-none-eabi-gcc`, Node.js (for `nwlink`), a host `gcc`, and SDL2
(fetched automatically on Windows; `libsdl2-dev` / `brew install sdl2`
elsewhere). On WSL, install npm inside WSL (`sudo apt-get install npm`) so
the Windows `npx` isn't used. See `CLAUDE.md` for the architecture and
project rules.

Started from NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c)
(BSD licence, see `LICENSE`). NumWorks is a registered trademark.
