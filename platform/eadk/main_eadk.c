/* Calculator backend (NumWorks N0120 via EADK). */
#include <eadk.h>

#include "../../game/game.h"
#include "../common/upscale.h"

const char eadk_app_name[] __attribute__((section(".rodata.eadk_app_name"))) =
    GAME_TITLE;
const uint32_t eadk_api_level
    __attribute__((section(".rodata.eadk_api_level"))) = 0;

/* Static so it lands in .bss and counts against the RAM budget at link time.
 * Not on the stack: the 32 KiB userland stack is shared with Epsilon. There
 * is no framebuffer: the game renders in bands and pushes each one. */
static color_t s_row[SCREEN_W * SCREEN_SCALE];

/* Defined by nwlink's linker script (see `make ram-report`). */
extern char _data_section_start_ram[], _heap_start[], _heap_end[];

void platform_ram_info(uint32_t *static_bytes, uint32_t *window_bytes) {
  *static_bytes = (uint32_t)(_heap_start - _data_section_start_ram);
  *window_bytes = (uint32_t)(_heap_end - _data_section_start_ram);
}

uint32_t platform_perf_micros(void) {
  return (uint32_t)(eadk_timing_millis() * 1000u);
}

static buttons_t read_buttons(void) {
  static const struct {
    eadk_key_t key;
    buttons_t button;
  } map[] = {
      {eadk_key_left, BTN_LEFT},   {eadk_key_up, BTN_UP},
      {eadk_key_down, BTN_DOWN},   {eadk_key_right, BTN_RIGHT},
      {eadk_key_ok, BTN_OK},       {eadk_key_back, BTN_BACK},
      {eadk_key_shift, BTN_SHIFT}, {eadk_key_alpha, BTN_ALPHA},
      {eadk_key_exe, BTN_EXE},
  };
  eadk_keyboard_state_t state = eadk_keyboard_scan();
  buttons_t held = 0;
  for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
    if (eadk_keyboard_key_down(state, map[i].key)) held |= map[i].button;
  }
  return held;
}

void platform_present_rows(int y, int h, const color_t *rows) {
  for (int i = 0; i < h; i++) {
    upscale_row(rows + i * FB_W, s_row);
    eadk_rect_t rect = {0, (uint16_t)((y + i) * SCREEN_SCALE), SCREEN_W,
                        SCREEN_SCALE};
    eadk_display_push_rect(rect, s_row);
  }
}

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  game_init(eadk_random());
  uint64_t next = eadk_timing_millis();
  for (;;) {
    /* Bands go out while the frame is still rendering, so start at a
     * vblank. Waiting here keeps the idle wait out of the game's timings. */
    eadk_display_wait_for_vblank();
    if (!game_update(read_buttons())) break;
    game_render();
    next += FRAME_MS;
    uint64_t now = eadk_timing_millis();
    if (now < next) {
      eadk_timing_msleep((uint32_t)(next - now));
    } else {
      next = now; /* running slow: don't try to catch up */
    }
  }
  return 0;
}
