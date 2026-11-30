# Two targets from one tree:
#   make device    build/device/app.nwa for the NumWorks N0120 (EADK)
#   make desktop   build/desktop/game(.exe), SDL2
#   make test      unit tests, replay determinism + golden screenshots, layering
#   make golden    re-record tests/golden/ after an intended rendering change
#   make all       all three (do this before calling any change done)
#   make run       install the .nwa on a calculator connected over USB
#   make clean
# Run from a POSIX shell (Git Bash on Windows). Q= for verbose output.

Q ?= @
BUILD := build
APP := app

# Budgets in KiB, enforced by `make device`. See CLAUDE.md for the reasoning.
RAM_BUDGET_KB ?= 100
FLASH_BUDGET_KB ?= 1024

GAME_SRC := $(wildcard game/*.c)
COMMON_SRC := $(wildcard platform/common/*.c)
EADK_SRC := $(wildcard platform/eadk/*.c)
SDL_SRC := $(wildcard platform/sdl/*.c)
TEST_SRC := $(wildcard tests/*.c)

.DEFAULT_GOAL := device
.PHONY: all device desktop test golden run clean check-layering

all: device desktop test

# ---------------------------------------------------------------- device ----

NWLINK := npx --yes -- nwlink@1.0.0
DEVICE_CC := arm-none-eabi-gcc
DEVICE_DIR := $(BUILD)/device

# nwlink is slow to start, so ask it for flags once, and only if needed.
EADK_CFLAGS = $(eval EADK_CFLAGS := $$(shell $(NWLINK) eadk-cflags-device))$(EADK_CFLAGS)
EADK_LDFLAGS = $(eval EADK_LDFLAGS := $$(shell $(NWLINK) eadk-ldflags-device))$(EADK_LDFLAGS)

DEVICE_CFLAGS = $(EADK_CFLAGS) -std=c11 -Os -Wall -Wextra -ggdb \
  -fdata-sections -ffunction-sections \
  -flto -fno-fat-lto-objects -fwhole-program -fvisibility=internal
DEVICE_LDFLAGS = $(EADK_LDFLAGS) --specs=nano.specs \
  -Wl,-e,main -Wl,-u,eadk_app_name -Wl,-u,eadk_app_icon -Wl,-u,eadk_api_level \
  -Wl,--gc-sections -flinker-output=nolto-rel

DEVICE_OBJ := $(patsubst %.c,$(DEVICE_DIR)/%.o,$(GAME_SRC) $(COMMON_SRC) $(EADK_SRC))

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

$(DEVICE_DIR)/%.o: %.c
	@mkdir -p $(@D)
	@echo "CC      $< (device)"
	$(Q)$(DEVICE_CC) $(DEVICE_CFLAGS) -MMD -MP -c $< -o $@

$(DEVICE_DIR)/icon.o: assets/icon.png
	@mkdir -p $(@D)
	@echo "ICON    $<"
	$(Q)$(NWLINK) png-icon-o $< $@

run: $(DEVICE_DIR)/$(APP).nwa
	@echo "INSTALL $<"
	$(Q)$(NWLINK) install-nwa $<

# --------------------------------------------------------------- desktop ----

HOST_CC ?= gcc
DESKTOP_DIR := $(BUILD)/desktop
HOST_CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -MMD -MP
DESKTOP_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,$(GAME_SRC) $(COMMON_SRC) $(SDL_SRC))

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

desktop: $(DESKTOP_BIN) $(SDL_RUNTIME)

$(DESKTOP_BIN): $(DESKTOP_OBJ)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ $(SDL_LIBS) -o $@

$(DESKTOP_DIR)/obj/%.o: %.c | $(SDL_STAMP)
	@mkdir -p $(@D)
	@echo "CC      $< (desktop)"
	$(Q)$(HOST_CC) $(HOST_CFLAGS) $(SDL_CFLAGS) -c $< -o $@

# ------------------------------------------------------------------ test ----

TEST_DIR := $(BUILD)/test
TEST_BIN := $(TEST_DIR)/run_tests$(EXE)
# Everything except the SDL main(): tests link game/ and the pure-C helpers.
TEST_OBJ := $(patsubst %.c,$(DESKTOP_DIR)/obj/%.o,$(TEST_SRC) $(GAME_SRC) $(COMMON_SRC) \
  $(filter-out %/main_sdl.c,$(SDL_SRC)))

# Golden screenshots: the demo replay must reproduce these byte for byte.
# Every 1x shot is kept, plus the final 2x one (it checks the upscaler path;
# 2x PNGs are 230 KB each, so not all of them are committed).
DEMO_REPLAY := tests/replays/demo.txt
DEMO_ARGS := --replay $(DEMO_REPLAY) --frames 120 --shot-every 30
GOLDEN_DIR := tests/golden/demo
GOLDEN_FILES := $(foreach f,000000 000030 000060 000090 000120,frame_$(f).png) \
  frame_000120_2x.png

test: check-layering $(TEST_BIN) desktop
	@echo "TEST    unit"
	$(Q)$(TEST_BIN)
	@echo "TEST    replay $(DEMO_REPLAY) is deterministic"
	$(Q)rm -rf $(TEST_DIR)/shots_a $(TEST_DIR)/shots_b
	$(Q)$(DESKTOP_BIN) $(DEMO_ARGS) --out $(TEST_DIR)/shots_a >/dev/null
	$(Q)$(DESKTOP_BIN) $(DEMO_ARGS) --out $(TEST_DIR)/shots_b >/dev/null
	$(Q)diff -r $(TEST_DIR)/shots_a $(TEST_DIR)/shots_b >/dev/null || \
	  { echo "two runs of $(DEMO_REPLAY) gave different frames" >&2; exit 1; }
	@echo "TEST    screenshots match $(GOLDEN_DIR)"
	$(Q)fail=0; for f in $(GOLDEN_FILES); do \
	  if [ ! -f $(GOLDEN_DIR)/$$f ]; then \
	    echo "missing golden $(GOLDEN_DIR)/$$f" >&2; fail=1; \
	  elif ! cmp -s $(GOLDEN_DIR)/$$f $(TEST_DIR)/shots_a/$$f; then \
	    echo "differs: $(TEST_DIR)/shots_a/$$f vs $(GOLDEN_DIR)/$$f" >&2; fail=1; \
	  fi; \
	done; \
	[ $$fail = 0 ] || { echo "if the change is intended: make golden" >&2; exit 1; }
	@echo "TEST    ok"

# Re-record the golden screenshots. Look at them before committing.
golden: desktop
	@echo "GOLDEN  $(GOLDEN_DIR)"
	$(Q)rm -rf $(TEST_DIR)/golden && mkdir -p $(GOLDEN_DIR)
	$(Q)$(DESKTOP_BIN) $(DEMO_ARGS) --out $(TEST_DIR)/golden >/dev/null
	$(Q)rm -f $(GOLDEN_DIR)/*.png
	$(Q)for f in $(GOLDEN_FILES); do cp $(TEST_DIR)/golden/$$f $(GOLDEN_DIR)/; done

$(TEST_BIN): $(TEST_OBJ)
	@mkdir -p $(@D)
	@echo "LD      $@"
	$(Q)$(HOST_CC) $^ -o $@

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
