/* RAM probe: a tiny calculator app that reserves PROBE_KB KiB of static
 * RAM, fills and checks it, says so, and exits on BACK. To find out
 * whether leaving an app resets the calculator (and wipes its storage)
 * for any app, or only past some RAM size: build a few sizes
 * (`make probe PROBE_KB=N`), install one, set the calculator to degrees,
 * open and leave the app, see if degrees survive. */
#include <eadk.h>
#include <stdio.h>

#ifndef PROBE_KB
#define PROBE_KB 1
#endif
#define STR2(x) #x
#define STR(x) STR2(x)

const char eadk_app_name[] __attribute__((section(".rodata.eadk_app_name"))) =
    "RAM " STR(PROBE_KB) "K";
const uint32_t eadk_api_level
    __attribute__((section(".rodata.eadk_api_level"))) = 0;

static volatile uint8_t s_big[PROBE_KB * 1024];
extern char _data_section_start_ram[], _heap_start[], _heap_end[];

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  uint32_t bad = 0;
  for (uint32_t i = 0; i < sizeof s_big; i++) s_big[i] = (uint8_t)(i * 7u + 1u);
  for (uint32_t i = 0; i < sizeof s_big; i++)
    bad += s_big[i] != (uint8_t)(i * 7u + 1u);
  char line[64];
  eadk_display_push_rect_uniform(eadk_screen_rect, eadk_color_white);
  snprintf(line, sizeof line, "RAM PROBE: %d KiB filled, %lu bad",
           PROBE_KB, (unsigned long)bad);
  eadk_display_draw_string(line, (eadk_point_t){10, 40}, false,
                           eadk_color_black, eadk_color_white);
  snprintf(line, sizeof line, "static %lu / window %lu bytes",
           (unsigned long)(_heap_start - _data_section_start_ram),
           (unsigned long)(_heap_end - _data_section_start_ram));
  eadk_display_draw_string(line, (eadk_point_t){10, 70}, false,
                           eadk_color_black, eadk_color_white);
  eadk_display_draw_string("BACK: exit", (eadk_point_t){10, 100}, false,
                           eadk_color_black, eadk_color_white);
  while (!eadk_keyboard_key_down(eadk_keyboard_scan(), eadk_key_back))
    eadk_timing_msleep(20);
  return 0;
}
