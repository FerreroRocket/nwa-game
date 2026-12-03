/* Camcorder post-filter: an optional tape-camera look over the rendered
 * scene, fused with the 2x scale-up on the way to the display (present.c),
 * so the scene is read once and the panel rows written once.
 *
 *   camfx_init()          builds the tables from tuning.h (game_init)
 *   camfx_frame(t)        once per rendered frame, before r_render: picks
 *                         this frame's noise and tracking glitch from t
 *   camfx_prepare(band)   per band, before the HUD: the tracking glitch
 *                         (rows shifted sideways, a line of snow), marked
 *                         in band->mask like the HUD
 *   camfx_row(...)        one screen row filtered and scaled into two
 *                         panel rows; masked pixels (HUD, snow, the
 *                         glitch's gap) are scaled as they are
 *
 * Per pixel: a horizontal softening first (VHS_SOFTEN: a weighted blend
 * with the left and right neighbours, into a row buffer); chromatic
 * aberration (VHS_CHROMA: red and blue read from pixels either side,
 * further apart towards the left and right edges, in spans of one
 * offset; the middle span, offset 0, as without it); then film
 * grain (an offset from a noise table read from a random
 * place each row), vignette and colour grade, all in one lookup per
 * channel: one table per vignette level and channel (VHS_LEVELS x (32 + 64
 * + 32 entries, padded for the grain), ~5 KB), chosen per span of one
 * level (the middle span, no vignette, is the level-0 table); then the 2x
 * scale and the scanline (the second panel row dimmed by VHS_SCANLINE
 * quarters). Everything depends only on t and the pixel's screen
 * position, so the image doesn't depend on the band height, and replays
 * stay deterministic. */
#ifndef GAME_CAMCORDER_H
#define GAME_CAMCORDER_H

#include <stdint.h>

#include "render/surface.h"

void camfx_init(void);
void camfx_frame(uint32_t t);
void camfx_prepare(const surface_t *band);
/* src: FB_W pixels of screen row y; mask: its SURF_MASK_W bytes or NULL;
 * out: 2 x SCREEN_W panel pixels (32-bit aligned). */
void camfx_row(const color_t *src, const uint8_t *mask, int y, color_t *out);

/* Work done since the last camfx_frame, for the cost model (bench.c). */
typedef struct {
  uint32_t px;           /* pixels graded */
  uint32_t rows_shifted; /* rows moved sideways by the wobble */
  uint32_t px_chroma;    /* ... of px, graded with the aberration (two
                            more loads) */
} camfx_stats_t;
const camfx_stats_t *camfx_stats(void);

/* After camfx_frame: a heavy tracking glitch this frame instead of the
 * usual one (ALI STRIKE), strength k 0..1 (0: none). */
void camfx_glitch(float k);
/* This frame's sideways shift of screen row y, pixels (0: none). */
int camfx_wobble_row(int y);
/* Test hook: no tracking glitch for the rest of this frame. */
void camfx_debug_no_wobble(void);

#endif
