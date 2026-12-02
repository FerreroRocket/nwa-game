/* Scaling shared by both backends, so the desktop shows exactly what the
 * calculator shows. Pure C, no backend dependencies. */
#ifndef PLATFORM_UPSCALE_H
#define PLATFORM_UPSCALE_H

#include "../platform.h"

/* Expand one FB_W-pixel row into a SCREEN_W x SCREEN_SCALE band of pixels
 * (SCREEN_W * SCREEN_SCALE entries, row-major). scan > 0 dims the band's
 * last panel row by scan quarters (1..3; see platform_set_scanlines). */
void upscale_row(const color_t *src, color_t *band, int scan);

/* Expand the whole framebuffer into a SCREEN_W x SCREEN_H image. */
void upscale_frame(const color_t fb[FB_H][FB_W], color_t *screen, int scan);

#endif
