#include "present.h"

#include <stddef.h>

#include "camcorder.h"
#include "perf.h"

/* 32-bit aligned: the scalers store two pixels at a time. */
static uint32_t s_buf[PRESENT_ROWS * SCREEN_SCALE * SCREEN_W / 2];
static uint32_t s_pushes;

#if SCREEN_SCALE != 2
#error "present.c scales by 2"
#endif

void present_scale_row(const color_t *src, color_t *out) {
  uint32_t *top = (uint32_t *)(void *)out;
  for (int x = 0; x < FB_W; x++) {
    const uint32_t c = src[x];
    top[x] = c | c << 16;
  }
  uint32_t *bot = (uint32_t *)(void *)(out + SCREEN_W);
  for (int x = 0; x < FB_W; x++) bot[x] = top[x];
}

void present_band(const surface_t *band, bool filter) {
  color_t *const buf = (color_t *)(void *)s_buf;
  for (int r0 = 0; r0 < band->h; r0 += PRESENT_ROWS) {
    const uint32_t t0 = platform_perf_micros();
    const int n = band->h - r0 < PRESENT_ROWS ? band->h - r0 : PRESENT_ROWS;
    for (int i = 0; i < n; i++) {
      const int r = r0 + i;
      const color_t *src = band->px + r * FB_W;
      color_t *out = buf + i * SCREEN_SCALE * SCREEN_W;
      if (filter) {
        const uint8_t *m = NULL;
        if (band->mask) {
          /* Only rows with something masked take the slow path. */
          const uint8_t *row = band->mask + r * SURF_MASK_W;
          for (int b = 0; b < SURF_MASK_W; b++)
            if (row[b]) {
              m = row;
              break;
            }
        }
        camfx_row(src, m, band->y0 + r, out);
      } else {
        present_scale_row(src, out);
      }
    }
    const uint32_t t1 = platform_perf_micros();
    perf_add(PS_POST, t1 - t0);
    platform_present_scaled(band->y0 + r0, n, buf);
    perf_add(PS_PUSH, platform_perf_micros() - t1);
    s_pushes++;
  }
}

uint32_t present_pushes(void) { return s_pushes; }
void present_frame(void) { s_pushes = 0; }
