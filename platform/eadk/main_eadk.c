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

/* No storage API in EADK: the save lives in RAM until the app exits. */
static uint8_t s_save[PLATFORM_SAVE_MAX];
static uint32_t s_save_len;

uint32_t platform_save_read(void *buf, uint32_t max) {
  uint32_t n = s_save_len < max ? s_save_len : max;
  for (uint32_t i = 0; i < n; i++) ((uint8_t *)buf)[i] = s_save[i];
  return n;
}

bool platform_save_write(const void *buf, uint32_t len) {
  if (len > PLATFORM_SAVE_MAX) return false;
  for (uint32_t i = 0; i < len; i++) s_save[i] = ((const uint8_t *)buf)[i];
  s_save_len = len;
  return true;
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
      {eadk_key_zero, BTN_NUM(0)},  {eadk_key_one, BTN_NUM(1)},
      {eadk_key_two, BTN_NUM(2)},   {eadk_key_three, BTN_NUM(3)},
      {eadk_key_four, BTN_NUM(4)},  {eadk_key_five, BTN_NUM(5)},
      {eadk_key_six, BTN_NUM(6)},   {eadk_key_seven, BTN_NUM(7)},
      {eadk_key_eight, BTN_NUM(8)}, {eadk_key_nine, BTN_NUM(9)},
  };
  /* One scan reads the whole key matrix, so any combination held at once
   * comes back (e.g. an arrow plus number keys). */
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

/* Rendering is capped at RENDER_HZ: frame k is due at k * 1000 / RENDER_HZ
 * ms after start. Physics runs TICKS_PER_FRAME ticks per frame while on
 * schedule. When a frame runs late, the schedule skips ahead to the current
 * frame slot and the next frame runs the ticks owed (at most
 * MAX_TICKS_PER_FRAME), so the game keeps real time. */
int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  game_init(eadk_random());
  const uint64_t start = eadk_timing_millis();
  uint32_t frame = 0; /* frame slot being drawn */
  uint32_t ticks = 0; /* ticks scheduled so far (simulated or dropped) */
  for (;;) {
    uint64_t due = start + (uint64_t)frame * 1000u / RENDER_HZ;
    uint64_t now = eadk_timing_millis();
    if (now < due) {
      eadk_timing_msleep((uint32_t)(due - now));
    } else {
      uint32_t slot = (uint32_t)((now - start) * RENDER_HZ / 1000u);
      if (slot > frame) frame = slot; /* late: skip the missed slots */
    }
    /* Bands go out while the frame is still rendering, so start at a
     * vblank. Waiting here keeps the idle wait out of the game's timings. */
    eadk_display_wait_for_vblank();
    buttons_t held = read_buttons();
    uint32_t target = (frame + 1u) * TICKS_PER_FRAME;
    uint32_t n = target - ticks;
    if (n > MAX_TICKS_PER_FRAME) n = MAX_TICKS_PER_FRAME;
    ticks = target;
    bool keep = true;
    for (uint32_t i = 0; i < n && keep; i++) keep = game_update(held);
    if (!keep) break;
    game_render();
    frame++;
  }
  return 0;
}
