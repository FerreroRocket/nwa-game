# Notes

## Progress

- 2026-11-30: Project scaffolded from numworks/epsilon-sample-app-c @ 958d485
  (BSD licence kept in `LICENSE`). Makefile rewritten for nwlink 1.0.0; the
  sample's 0.0.16 pin crashes on current Node. Platform layer (EADK + SDL2),
  replay/PNG tooling, tests and budget checks are in place. `make all` passes.
  No game code yet: `game/game.c` is a test pattern (gradient, border,
  sweeping bar, movable cursor) that only exists to exercise the platform.
- 2026-11-30: Pushed to github.com/FerreroRocket/nwa-game (private). CI
  (`make all` on Ubuntu) passes. It installs the Arm toolchain via
  carlosperate/arm-none-eabi-gcc-action because apt's gcc-arm-none-eabi hung.
  Fixed a Linux-only clash: desktop objects now go in `build/desktop/obj/`.
  Desktop build tried interactively on Windows: window, keyboard and quit work.
- 2026-11-30: Milestone 2, replay/screenshot harness (desktop only; device
  `.nwa`/`.bin` byte-identical before and after). Replays are now event
  scripts (`30 RIGHT down`; replaced the old run-length `.rpl`). `--replay`
  runs headless. Each shot saves 1x + 2x PNGs (`--out`, `--shot-every`).
  `--record` writes the same format. `make test` checks
  `tests/replays/demo.txt` is deterministic and matches
  `tests/golden/demo/`; `make golden` re-records it. The demo's dot positions
  were checked by eye and by decoding the PNGs.

## Known issues / open questions

- **Not yet run on a real calculator.** The `.nwa` (`build/device/app.nwa`)
  links fully against nwlink's device script, but installing it on an N0120
  (`make run` or my.numworks.com/apps) is untested.
- Real RAM window and free flash on the target calculator are unmeasured (see
  CLAUDE.md, Hardware limits). To do: a debug readout of
  `_heap_end - _data_section_start_ram` on device, then revisit the budgets.
- The stack headroom left by Epsilon below the 32 KiB userland stack is
  unknown.
- `--record` with real key presses has only been unit-tested (writer →
  parser round trip), not played by hand yet.
- Goldens are uncompressed PNGs (~58 KB at 1x, 230 KB at 2x), so only the
  1x shots plus the final 2x are committed.
- WSL needs its own npm (`sudo apt-get install npm`); otherwise `npx`
  resolves to the Windows one, which hands back Windows include paths and
  `make device` fails. Installed on this machine, and plain `make all` passes.
- The `.nwa` embeds nwlink's install path in its debug info, so its hash
  depends on where npx cached nwlink. The `.bin` and the stripped code don't.
- CI builds the `.nwa` but doesn't upload it as an artifact.
- CI uses Arm GCC 14.2; local is 15.2. Device binaries differ slightly.
- Game name is the placeholder `Proto` (`GAME_TITLE` in `game/game.h`).
- `LICENSE` is the sample's BSD licence. Choose a licence for the project.
