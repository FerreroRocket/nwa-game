#include "upscale.h"

#include <string.h>

void upscale_row(const color_t *src, color_t *band) {
  color_t *out = band;
  for (int x = 0; x < FB_W; x++) {
    for (int s = 0; s < SCREEN_SCALE; s++) *out++ = src[x];
  }
  for (int s = 1; s < SCREEN_SCALE; s++) {
    memcpy(band + s * SCREEN_W, band, SCREEN_W * sizeof(color_t));
  }
}

void upscale_frame(const color_t fb[FB_H][FB_W], color_t *screen) {
  for (int y = 0; y < FB_H; y++) {
    upscale_row(fb[y], screen + (size_t)y * SCREEN_SCALE * SCREEN_W);
  }
}
