# Notes

## Progress

- 2026-11-30: Project scaffolded from numworks/epsilon-sample-app-c @ 958d485
  (BSD licence kept in `LICENSE`). Makefile rewritten for nwlink 1.0.0; the
  sample's 0.0.16 pin crashes on current Node. Platform layer (EADK + SDL2),
  replay/PNG tooling, tests and budget checks are in place. `make all` passes.
  No game code yet: `game/game.c` is a test pattern (gradient, border,
  sweeping bar, movable cursor) that only exists to exercise the platform.

## Known issues / open questions

- **Not yet run on a real calculator.** The `.nwa` links fully against
  nwlink's device script, but `make run` on an N0120 is still untested.
- Real RAM window and free flash on the target calculator are unmeasured (see
  CLAUDE.md, Hardware limits). To do: a debug readout of
  `_heap_end - _data_section_start_ram` on device, then revisit the budgets.
- The stack headroom left by Epsilon below the 32 KiB userland stack is
  unknown.
- Game name is the placeholder `Proto` (`GAME_TITLE` in `game/game.h`).
- `LICENSE` is the sample's BSD licence. Choose a licence for the project.
- `.github/workflows/build.yml` mirrors `make all` but has never run (no
  remote yet).
