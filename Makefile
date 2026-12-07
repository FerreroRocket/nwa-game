# Two targets from one tree:
#   make device    build/device/app.nwa for the NumWorks N0120 (EADK)
#   make desktop   build/desktop/game(.exe), SDL2
#   make test      unit tests, replay determinism + golden screenshots, layering
#   make golden    re-record tests/golden/ after an intended rendering change
#   make all       all three (do this before calling any change done)
#   make run       install the .nwa on a calculator connected over USB
#   make ram-report  RAM layout and the biggest RAM users (device build)
#   make clean
# Run from a POSIX shell (Git Bash on Windows). Q= for verbose output.

Q ?= @
BUILD := build
APP := app

# Budgets in KiB, enforced by `make device`. See CLAUDE.md for the reasoning.
RAM_BUDGET_KB ?= 128
FLASH_BUDGET_KB ?= 1536

# Band height (rows rendered and pushed at a time): sizes the renderer's band
# buffers and sets the default. Empty = the defaults in game/. Use a separate
# BUILD dir per value (objects don't track flags), e.g.
#   make device BUILD=build/b8 BAND_H=8
BAND_H ?=
BAND_CFLAGS := $(if $(BAND_H),-DR_BAND_H_MAX=$(BAND_H) -DBAND_H_DEFAULT=$(BAND_H))

GAME_SRC := $(sort $(wildcard game/*.c game/*/*.c) game/level_data.c game/textures.c \
  game/characters.c)
LEVELS := $(sort $(wildcard levels/*.lvl))
EADK_SRC := $(wildcard platform/eadk/*.c) platform/eadk/extapp_storage/storage.c
SDL_SRC := $(wildcard platform/sdl/*.c)
TEST_SRC := $(filter-out tests/bench.c tests/charsheet.c,$(wildcard tests/*.c))

.DEFAULT_GOAL := device
.PHONY: all device desktop test golden run clean check-layering ram-report bench charsheet

all: device desktop test

# ---------------------------------------------------------------- levels ----

# game/level_data.c: see below (after the host compiler and EXE).

# game/decals.[ch]: the decal art, drawn by a script (also committed).
game/decals.c game/decals.h &: tools/gen-decals.py
	@echo "DECALS  game/decals.c"
	$(Q)python3 tools/gen-decals.py

# game/textures.[ch]: the surface textures, drawn by a script (committed).
game/textures.c game/textures.h &: tools/gen-textures.py
	@echo "TEXTURE game/textures.c"
	$(Q)python3 tools/gen-textures.py

# game/characters.[ch]: the riders (data table, meshes, shirt art), drawn
# by a script (committed).
game/characters.c game/characters.h &: tools/gen-characters.py game/tuning.h
	@echo "CHARS   game/characters.c"
	$(Q)python3 tools/gen-characters.py

# ---------------------------------------------------------------- device ----

NWLINK := npx --yes -- nwlink@1.0.0
DEVICE_CC := arm-none-eabi-gcc
DEVICE_DIR := $(BUILD)/device

# nwlink is slow to start, so ask it for flags once, and only if needed.
EADK_CFLAGS = $(eval EADK_CFLAGS := $$(shell $(NWLINK) eadk-cflags-device))$(EADK_CFLAGS)
EADK_LDFLAGS = $(eval EADK_LDFLAGS := $$(shell $(NWLINK) eadk-ldflags-device))$(EADK_LDFLAGS)

DEVICE_CFLAGS = $(EADK_CFLAGS) $(BAND_CFLAGS) -std=c11 -Os -Wall -Wextra -ggdb \
  -fno-math-errno -fdata-sections -ffunction-sections \
  -flto -fno-fat-lto-objects -fwhole-program -fvisibility=internal \
  $(DEVICE_EXTRA_CFLAGS)
# Diagnostic build that never touches Epsilon's storage (saves are
# session-only): make device DEVICE_DIR=build/nostorage \
#   DEVICE_EXTRA_CFLAGS=-DNO_STORAGE  (install: make run with the same)
DEVICE_LDFLAGS = $(EADK_LDFLAGS) --specs=nano.specs -lm -Wl,-Map=$(DEVICE_DIR)/$(APP).map \
  -Wl,-e,main -Wl,-u,eadk_app_name -Wl,-u,eadk_app_icon -Wl,-u,eadk_api_level \
  -Wl,--gc-sections -flinker-output=nolto-rel

DEVICE_OBJ := $(patsubst %.c,$(DEVICE_DIR)/%.o,$(GAME_SRC) $(EADK_SRC))

# The .nwa is a relocatable object; linking it to .elf/.bin with nwlink's
# device linker script is what catches undefined symbols and gives real sizes.
device: $(DEVICE_DIR)/$(APP).nwa $(DEVICE_DIR)/$(APP).elf $(DEVICE_DIR)/$(APP).bin
	$(Q)sh tools/check-budget.sh $(DEVICE_DIR)/$(APP).elf $(DEVICE_DIR)/$(APP).bin \
	  $(RAM_BUDGET_KB) $(FLASH_BUDGET_KB)

$(DEVICE_DIR)/$(APP).nwa: $(DEVICE_OBJ) $(DEVICE_DIR)/icon.o
	@echo "LD      $@"
	$(Q)$(DEVICE_CC) $(DEVICE_CFLAGS) $(DEVICE_LDFLAGS) $^ -o $@

$(DEVICE_DIR)/%.elf: $(DEVICE_DIR)/%.nwa
	@echo "ELF     $@"
	$(Q)$(NWLINK) nwa-elf $< $@

$(DEVICE_DIR)/%.bin: $(DEVICE_DIR)/%.nwa
	@echo "BIN     $@"
	$(Q)$(NWLINK) nwa-bin $< $@

# RAM probe (tools/ramprobe/probe.c): a tiny app reserving PROBE_KB KiB,
# to tell whether leaving an app resets the calculator for any app or only
# past some RAM size. make probe PROBE_KB=N; make probe-run PROBE_KB=N.
PROBE_KB ?= 1
PROBE_DIR = $(BUILD)/probe-$(PROBE_KB)
probe: $(DEVICE_DIR)/icon.o
	@mkdir -p $(PROBE_DIR)
	@echo "PROBE   $(PROBE_DIR)/probe.nwa ($(PROBE_KB) KiB)"
	$(Q)$(DEVICE_CC) $(EADK_CFLAGS) -std=c11 -Os -DPROBE_KB=$(PROBE_KB) \
	  tools/ramprobe/probe.c $(DEVICE_DIR)/icon.o $(EADK_LDFLAGS) \
	  --specs=nano.specs -Wl,-e,main -Wl,-u,eadk_app_name \
	  -Wl,-u,eadk_app_icon -Wl,-u,eadk_api_level -Wl,--gc-sections \
	  -o $(PROBE_DIR)/probe.nwa
	$(Q)$(NWLINK) nwa-elf $(PROBE_DIR)/probe.nwa $(PROBE_DIR)/probe.elf
probe-run: probe
	$(Q)$(NWLINK) install-nwa $(PROBE_DIR)/probe.nwa
.PHONY: probe probe-run

# The vendored storage library, unmodified: C89 inline semantics for its
# `inline` helper, and its warnings aren't ours to fix.
$(DEVICE_DIR)/platform/eadk/extapp_storage/storage.o: DEVICE_CFLAGS += -fgnu89-inline -w

# The rasteriser's per-pixel loops at -O2 (the rest stays -Os for size).
# Under LTO the level is kept per function, from the file it came from.
$(DEVICE_DIR)/game/render/raster.o: DEVICE_CFLAGS += $(RASTER_OPT)
RASTER_OPT ?= -O2

$(DEVICE_DIR)/%.o: %.c
	@mkdir -p $(@D)
	@echo "CC      $< (device)"
	$(Q)$(DEVICE_CC) $(DEVICE_CFLAGS) -MMD -MP -c $< -o $@

$(DEVICE_DIR)/icon.o: assets/icon.png
	@mkdir -p $(@D)
	@echo "ICON    $<"
	$(Q)$(NWLINK) png-icon-o $< $@

# The map comes from linking the .nwa (-Wl,-Map); sizes and layout from the
# .elf that nwlink links with its device linker script.
ram-report: device
	$(Q)sh tools/ram-report.sh $(DEVICE_DIR)/$(APP).elf $(DEVICE_DIR)/$(APP).map

run: $(DEVICE_DIR)/$(APP).nwa
	@echo "INSTALL $<"
	$(Q)$(NWLINK) install-nwa $<

# --------------------------------------------------------------- desktop ----

HOST_CC ?= gcc
DESKTOP_DIR := $(BUILD)/desktop
# Float results must not depend on the host (golden screenshots): no FMA
# contraction, and sqrtf as the plain IEEE instruction.
HOST_CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -MMD -MP \
  -ffp-contract=off -fno-math-errno
DESKTOP_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,$(GAME_SRC) $(SDL_SRC))

ifeq ($(OS),Windows_NT)
  # SDL2's official MinGW build, fetched on first use (checksum-pinned).
  EXE := .exe
  SDL2_DIR := third_party/SDL2
  SDL_STAMP := $(SDL2_DIR)/.version
  SDL_CFLAGS := -I$(SDL2_DIR)/include/SDL2
  SDL_LIBS := -L$(SDL2_DIR)/lib -lSDL2
  SDL_RUNTIME := $(DESKTOP_DIR)/SDL2.dll

$(SDL_STAMP): tools/fetch-sdl2.sh
	$(Q)sh tools/fetch-sdl2.sh

$(SDL_RUNTIME): $(SDL_STAMP)
	@mkdir -p $(@D)
	$(Q)cp $(SDL2_DIR)/bin/SDL2.dll $@
else
  # System SDL2 (apt install libsdl2-dev / brew install sdl2).
  EXE :=
  SDL_STAMP :=
  SDL_CFLAGS = $(shell sdl2-config --cflags)
  SDL_LIBS = $(shell sdl2-config --libs)
  SDL_RUNTIME :=
endif

DESKTOP_BIN := $(DESKTOP_DIR)/game$(EXE)

# game/level_data.c is generated from levels/*.lvl (and committed, like
# game/meshes.c). It's remade whenever a level or the converter changes.
# The converter runs tools/pvs.c (chunk visibility) as a host tool.
PVS_BIN := $(BUILD)/tools/pvs$(EXE)
game/level_data.c: tools/gen-level.py tools/gen-decals.py tools/gen-textures.py $(LEVELS) game/tricks.h game/meshes.h game/tuning.h $(PVS_BIN)
	@echo "LEVEL   $@"
	$(Q)PVS_TOOL=$(PVS_BIN) python3 tools/gen-level.py $(LEVELS) > $@.tmp && mv $@.tmp $@

$(PVS_BIN): tools/pvs.c
	@mkdir -p $(@D)
	@echo "CC      $< (host tool)"
	$(Q)$(HOST_CC) -std=c11 -O2 -Wall -Wextra $< -lm -o $@


desktop: $(DESKTOP_BIN) $(SDL_RUNTIME)

$(DESKTOP_BIN): $(DESKTOP_OBJ)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ $(SDL_LIBS) -lm -o $@

$(DESKTOP_DIR)/obj/%.o: %.c | $(SDL_STAMP)
	@mkdir -p $(@D)
	@echo "CC      $< (desktop)"
	$(Q)$(HOST_CC) $(HOST_CFLAGS) $(SDL_CFLAGS) -c $< -o $@

# ------------------------------------------------------------------ test ----

TEST_DIR := $(BUILD)/test
TEST_BIN := $(TEST_DIR)/run_tests$(EXE)
# Everything except the SDL main(): tests link game/ and the pure-C helpers.
TEST_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,$(TEST_SRC) $(GAME_SRC) \
  $(filter-out %/main_sdl.c,$(SDL_SRC)) platform/eadk/save_store.c)

# Golden screenshots: each replay tests/replays/NAME.txt must reproduce
# tests/golden/NAME/ byte for byte. REPLAYS lists NAME:N, a screenshot every
# N frames; all 1x shots are kept, plus the final 2x one (it checks the
# upscaler path; 2x PNGs are ~230 KB, so not all are committed).
REPLAYS := ramp:15 carve:30 slide:30 slide90:12 ollie:5 kickflip:3 \
  ollie_indy:5 kickflip_grab:5 push3:4 ramp_grab:6 grind_rail:8 \
  kickflip_boardslide:8 manual_link:8 bail_grab:8 challenge_stairs:12 challenge_bowl:10 challenge_mega:15 camcorder:4 night:10 \
  bowl_airout:6 vert_air:15 spin360:4 backflip:5 flip_bail:5 double_backflip:4 triple_backflip:4 park_drop:6 mega_drop:6 backwall_qp:8 \
  characters:10 pump:10 ali_strike:10 loop:8 pipe:8 loop_slow:8 drain:40 drain_night:70 spillway:15
GOLDEN_ROOT := tests/golden
SHOTS = $(DESKTOP_BIN) --replay tests/replays/$(1).txt --shot-every $(2) \
  --out $(3) >/dev/null

# Frame-time benchmark (tests/bench.c): flies the camera through the city
# and estimates the worst N0120 frame; also prints the device RAM and flash.
BENCH_BIN := $(TEST_DIR)/bench$(EXE)
BENCH_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,tests/bench.c $(GAME_SRC))

$(BENCH_BIN): $(BENCH_OBJ)
	@mkdir -p $(@D)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ -lm -o $@

bench: $(BENCH_BIN) device
	$(Q)$(BENCH_BIN) city
	$(Q)$(BENCH_BIN) city --camcorder
	$(Q)sh tools/check-budget.sh $(DEVICE_DIR)/$(APP).elf $(DEVICE_DIR)/$(APP).bin \
	  $(RAM_BUDGET_KB) $(FLASH_BUDGET_KB)

# Character sheet (tests/charsheet.c): every character from the front, side
# and back, close up and at their in-game size -> docs/characters.png (and
# doubled, for viewing, captures/characters_2x.png).
CHARSHEET_BIN := $(TEST_DIR)/charsheet$(EXE)
CHARSHEET_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,tests/charsheet.c \
  platform/sdl/png.c $(GAME_SRC))

$(CHARSHEET_BIN): $(CHARSHEET_OBJ)
	@mkdir -p $(@D)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ -lm -o $@

charsheet: $(CHARSHEET_BIN)
	$(Q)mkdir -p docs captures
	$(Q)$(CHARSHEET_BIN) docs/characters.png captures/characters_2x.png

test: check-layering $(TEST_BIN) $(BENCH_BIN) desktop $(PVS_BIN)
	@echo "TEST    level converter"
	$(Q)PVS_TOOL=$(PVS_BIN) python3 tools/test_gen_level.py -q 2>&1 | tail -n 1
	@echo "TEST    unit"
	$(Q)$(TEST_BIN)
	@echo "TEST    frame time (estimated N0120, city fly-through)"
	$(Q)$(BENCH_BIN) city
	@echo "TEST    frame time with the camcorder filter on"
	$(Q)$(BENCH_BIN) city --camcorder
	$(Q)for spec in $(REPLAYS); do \
	  r=$${spec%%:*}; n=$${spec##*:}; \
	  echo "TEST    replay $$r: deterministic, matches $(GOLDEN_ROOT)/$$r"; \
	  rm -rf $(TEST_DIR)/$$r $(TEST_DIR)/$$r.b; \
	  $(call SHOTS,$$r,$$n,$(TEST_DIR)/$$r) || exit 1; \
	  $(call SHOTS,$$r,$$n,$(TEST_DIR)/$$r.b) || exit 1; \
	  diff -r $(TEST_DIR)/$$r $(TEST_DIR)/$$r.b >/dev/null || \
	    { echo "two runs of replay $$r gave different frames" >&2; exit 1; }; \
	  fail=0; found=0; \
	  for g in $(GOLDEN_ROOT)/$$r/*.png; do \
	    [ -f "$$g" ] || continue; found=1; \
	    f=$(TEST_DIR)/$$r/$${g##*/}; \
	    cmp -s "$$g" "$$f" || { echo "differs: $$f vs $$g" >&2; fail=1; }; \
	  done; \
	  [ $$found = 1 ] || { echo "no goldens in $(GOLDEN_ROOT)/$$r" >&2; fail=1; }; \
	  for f in $(TEST_DIR)/$$r/*.png; do \
	    case $$f in *_2x.png) continue;; esac; \
	    [ -f $(GOLDEN_ROOT)/$$r/$${f##*/} ] || \
	      { echo "missing golden for $$f" >&2; fail=1; }; \
	  done; \
	  [ $$fail = 0 ] || { echo "if the change is intended: make golden" >&2; exit 1; }; \
	done
	@echo "TEST    ok"

# Re-record the golden screenshots. Look at them before committing.
golden: desktop
	$(Q)for spec in $(REPLAYS); do \
	  r=$${spec%%:*}; n=$${spec##*:}; \
	  echo "GOLDEN  $(GOLDEN_ROOT)/$$r"; \
	  rm -rf $(TEST_DIR)/golden/$$r $(GOLDEN_ROOT)/$$r; \
	  mkdir -p $(GOLDEN_ROOT)/$$r; \
	  $(call SHOTS,$$r,$$n,$(TEST_DIR)/golden/$$r) || exit 1; \
	  cp $$(ls $(TEST_DIR)/golden/$$r/*.png | grep -v _2x) $(GOLDEN_ROOT)/$$r/; \
	  cp $$(ls $(TEST_DIR)/golden/$$r/*_2x.png | sort | tail -n 1) $(GOLDEN_ROOT)/$$r/; \
	done

$(TEST_BIN): $(TEST_OBJ)
	@mkdir -p $(@D)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ -lm -o $@

# game/ talks to the outside only through platform/platform.h and game.h.
check-layering:
	@echo "CHECK   game/ layering"
	$(Q)! grep -rnE '#[[:space:]]*include[[:space:]]*[<"](eadk|SDL)' game/ || \
	  { echo "game/ must not include backend headers" >&2; exit 1; }
	$(Q)! grep -rnE '\b(eadk|SDL)_[A-Za-z]' game/ || \
	  { echo "game/ must not call backend APIs" >&2; exit 1; }
	$(Q)! grep -rnE 'platform/(eadk|sdl|common)/' game/ || \
	  { echo "game/ may only include platform/platform.h" >&2; exit 1; }
	$(Q)! grep -rnE '\b(malloc|calloc|realloc|free)[[:space:]]*\(' game/ || \
	  { echo "game/ must not allocate (static memory only)" >&2; exit 1; }

# ----------------------------------------------------------------- misc ----

clean:
	@echo "CLEAN"
	$(Q)rm -rf $(BUILD)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
