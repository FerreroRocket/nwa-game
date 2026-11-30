/* Tiny 3x5 pixel font (original glyphs) for debug readouts, drawn straight
 * into the framebuffer. Uppercase letters, digits and . : - / only; other
 * characters draw as blanks. */
#ifndef RENDER_TEXT_H
#define RENDER_TEXT_H

#include "../../platform/platform.h"

#define TEXT_GLYPH_W 3
#define TEXT_GLYPH_H 5
#define TEXT_ADVANCE 4 /* glyph + 1 px spacing */

/* Width in pixels of s (no trailing spacing). */
int text_width(const char *s);
void text_draw(color_t fb[FB_H][FB_W], int x, int y, const char *s,
               color_t color);
/* Filled rectangle, clipped to the framebuffer. */
void fill_rect(color_t fb[FB_H][FB_W], int x, int y, int w, int h,
               color_t color);

#endif
