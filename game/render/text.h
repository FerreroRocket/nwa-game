/* Tiny 3x5 pixel font (original glyphs) for debug readouts, drawn in screen
 * coordinates onto a band of the screen (clipped to its rows). Uppercase letters, digits and + - . / : ! ? , ' ( ) < > = % only; other
 * characters draw as blanks. */
#ifndef RENDER_TEXT_H
#define RENDER_TEXT_H

#include "../../platform/platform.h"
#include "surface.h"

#define TEXT_GLYPH_W 3
#define TEXT_GLYPH_H 5
#define TEXT_ADVANCE 4 /* glyph + 1 px spacing */

/* Width in pixels of s (no trailing spacing). */
int text_width(const char *s);
void text_draw(const surface_t *sf, int x, int y, const char *s,
               color_t color);
/* Text drawn `scale` times bigger (width: text_width(s) * scale). */
void text_draw_scaled(const surface_t *sf, int x, int y, const char *s,
                      color_t color, int scale);
/* Filled rectangle, clipped to the band. */
void fill_rect(const surface_t *sf, int x, int y, int w, int h,
               color_t color);
/* Marks pixels x0 .. x1 - 1 of screen row y in sf->mask (non-NULL). */
void surf_mask_span(const surface_t *sf, int y, int x0, int x1);

#endif
