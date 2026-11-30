# Two targets from one tree:
#   make device    build/device/app.nwa for the NumWorks N0120 (EADK)
#   make desktop   build/desktop/game(.exe), SDL2
#   make test      unit tests, headless replay smoke test, layering checks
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
.PHONY: all device desktop test run clean check-layering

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
SMOKE_REPLAY := tests/replays/smoke.rpl
SMOKE_LAST_FRAME := $(TEST_DIR)/frames/frame_000085.png

test: check-layering $(TEST_BIN) desktop
	@echo "TEST    unit"
	$(Q)$(TEST_BIN)
	@echo "TEST    headless replay $(SMOKE_REPLAY)"
	$(Q)rm -rf $(TEST_DIR)/frames
	$(Q)$(DESKTOP_BIN) --headless --replay $(SMOKE_REPLAY) \
	  --dump $(TEST_DIR)/frames --dump-every 1000 >/dev/null
	$(Q)test -f $(SMOKE_LAST_FRAME) || \
	  { echo "smoke test: $(SMOKE_LAST_FRAME) missing" >&2; exit 1; }
	@echo "TEST    ok"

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
