#include "upscale.h"

#include <string.h>

/* A quarter of each RGB565 channel (rounded down), in place: subtracting
 * up to 3 of these never borrows across channels. */
#define QUARTER_MASK 0x39E7u

void upscale_row(const color_t *src, color_t *band, int scan) {
  color_t *out = band;
  for (int x = 0; x < FB_W; x++) {
    for (int s = 0; s < SCREEN_SCALE; s++) *out++ = src[x];
  }
  const int plain = scan > 0 ? SCREEN_SCALE - 1 : SCREEN_SCALE;
  for (int s = 1; s < plain; s++) {
    memcpy(band + s * SCREEN_W, band, SCREEN_W * sizeof(color_t));
  }
  if (scan <= 0) return;
  /* The last panel row of each screen row is the scanline: dimmed once per
   * source pixel, then repeated like the others. */
  const uint32_t k = scan > 3 ? 3u : (uint32_t)scan;
  out = band + (SCREEN_SCALE - 1) * SCREEN_W;
  for (int x = 0; x < FB_W; x++) {
    const uint32_t p = src[x];
    const color_t d = (color_t)(p - k * ((p >> 2) & QUARTER_MASK));
    for (int s = 0; s < SCREEN_SCALE; s++) *out++ = d;
  }
}

void upscale_frame(const color_t fb[FB_H][FB_W], color_t *screen, int scan) {
  for (int y = 0; y < FB_H; y++) {
    upscale_row(fb[y], screen + (size_t)y * SCREEN_SCALE * SCREEN_W, scan);
  }
}
