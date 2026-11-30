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
| `make test`    | layering checks, unit tests (`tests/`), replay determinism + golden screenshots |
| `make golden`  | re-record `tests/golden/` after an intended rendering change |
| `make all`     | all of the above. **Run before calling any change done.** |
| `make run`     | install the `.nwa` on a calculator connected over USB |

Toolchain on this machine (scoop): `arm-none-eabi-gcc` 15.2, MinGW-w64 `gcc`
16.2, Node 26, GNU make 4.4.

## Architecture

```
game/            all game code; platform-independent C11
  game.h         the only interface backends call: game_init/update/render
platform/
  platform.h     the contract game/ may include: FB_W×FB_H, color_t (RGB565),
                 buttons_t, FRAME_MS
  common/        pure-C helpers shared by both backends (2× upscaler)
  eadk/          calculator backend: main(), keyboard, display push, timing
  sdl/           desktop backend: window, keyboard, replay, record, screenshots
tests/           host unit tests, replays/*.txt, golden/ screenshots
tools/           build helper scripts
assets/          icon.png (55×56) and other original assets
```

- The backend owns `main()`, the framebuffer and the frame loop. Each frame:
  read buttons → `game_update(held)` → `game_render(fb)` → present.
- Render at **160×120 RGB565**; backends scale **2×** to the 320×240 panel
  with the shared `upscale_row()`, so the desktop shows exactly what the
  calculator shows.
- `game/` never includes `eadk.h`, `SDL.h` or anything under
  `platform/{eadk,sdl,common}/`, and never calls `eadk_*`/`SDL_*`.
  `make test` greps for this and fails.
- Fixed step: one `game_update` per frame (`FRAME_MS` = 33). No wall-clock
  time and no RNG except from the seed passed to `game_init`, so replays are
  deterministic.
- If the game needs a new capability (e.g. save data), add it to
  `platform/platform.h` and implement it in **both** backends.

## Checking your own rendering

```sh
# replay an input script headlessly (no window, no clock) and save screenshots:
# DIR/frame_NNNNNN.png (160x120) and DIR/frame_NNNNNN_2x.png (320x240)
build/desktop/game --replay tests/replays/demo.txt --frames 120 \
    --shot-every 30 --out captures/demo
# record a new script by playing (window; Esc stops and saves)
build/desktop/game --record captures/new.txt
```

Then view the PNGs (Read tool). `captures/` and `shots/` are gitignored.
Replay format (documented in `platform/sdl/replay.h`): one event per line,
`<frame> <KEY> down|up` (keys `LEFT UP DOWN RIGHT OK BACK SHIFT ALPHA EXE`),
plus optional `seed N` and `<frame> end`. An event at frame N affects update N,
so it first shows in screenshot N+1. A replay always runs identically (default
seed 0). `--window` watches a replay instead. Commit replays that test
something to `tests/replays/`.

`make test` runs `tests/replays/demo.txt` twice (it must give identical frames)
and byte-compares the shots against `tests/golden/demo/`. After an
**intended** rendering change, run `make golden`, look at the new PNGs, and
commit them.

Desktop keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,
LCtrl = Alpha, Space = EXE, Esc = quit.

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
  size can't be derived offline. It is at least the Python heap (64 KiB) plus
  Poincaré's pools, so ~100–125 KB is plausible but **unverified**.
  **Working budget: ≤ 100 KiB static (.data + .bss), enforced by
  `make device`** (`RAM_BUDGET_KB`).
- **Flash:** external apps live between the end of Epsilon's userland code
  (64 KiB-aligned) and the end of the 4 MiB slot (less kernel, extra-data and
  persisting-bytes sectors). They are **shared by all installed apps** and
  allocated in 64 KiB sectors. The total is at most ~3.8 MiB minus Epsilon's
  size, so **2.5 MB is very likely too generous.** **Working budget: ≤ 1 MiB,
  enforced by `make device`** (`FLASH_BUDGET_KB`). Raise it only after
  measuring on a real calculator.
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
