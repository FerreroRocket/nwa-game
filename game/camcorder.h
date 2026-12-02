/* Camcorder post-filter: an optional tape-camera look over the rendered
 * scene, applied to each band after rasterising and before the HUD and the
 * push (so the HUD stays crisp and steady).
 *
 *   camfx_init()          builds the tables from tuning.h (game_init)
 *   camfx_frame(t)        once per rendered frame, before r_render: picks
 *                         this frame's noise and tracking glitch from t
 *   camfx_band(band)      filters one band in place
 *
 * Per pixel: film grain (a per-pixel offset into the tables), vignette
 * (a level from two small per-column / per-row tables) and colour grade,
 * all in one lookup per channel: one table per vignette level and channel
 * (VHS_LEVELS x (32 + 64 + 32 entries, padded for the grain), ~5 KB).
 * Then the tracking wobble shifts whole rows sideways. Scanlines are the
 * backends' (platform_set_scanlines). Everything depends only on t and the
 * pixel's screen position, so the image doesn't depend on the band height,
 * and replays stay deterministic. */
#ifndef GAME_CAMCORDER_H
#define GAME_CAMCORDER_H

#include <stdint.h>

#include "render/surface.h"

void camfx_init(void);
void camfx_frame(uint32_t t);
void camfx_band(const surface_t *band);

/* Work done since the last camfx_frame, for the cost model (bench.c). */
typedef struct {
  uint32_t px;           /* pixels graded */
  uint32_t rows_shifted; /* rows moved sideways by the wobble */
} camfx_stats_t;
const camfx_stats_t *camfx_stats(void);

/* This frame's sideways shift of screen row y, pixels (0: none). */
int camfx_wobble_row(int y);
/* Test hook: no tracking glitch for the rest of this frame. */
void camfx_debug_no_wobble(void);

#endif
