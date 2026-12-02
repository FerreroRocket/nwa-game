/* Getting a finished band to the display: scaled 2x here, in the game
 * (with the camcorder filter fused in when it's on, camcorder.h), into a
 * buffer of PRESENT_ROWS screen rows, pushed with one
 * platform_present_scaled() call per PRESENT_ROWS rows. */
#ifndef GAME_PRESENT_H
#define GAME_PRESENT_H

#include <stdbool.h>

#include "render/surface.h"

/* Screen rows per push: 2 x SCREEN_W x 2 B each (2.5 KB), so 6.4 KB of
 * buffer. The push count per frame is FB_H / PRESENT_ROWS (rounded up per
 * band). */
#define PRESENT_ROWS 5

/* Scales the band and pushes it; filter: through the camcorder filter
 * (band->mask, if set, marks pixels to leave as they are). */
void present_band(const surface_t *band, bool filter);

/* One screen row scaled 2x, no filter: two identical panel rows. */
void present_scale_row(const color_t *src, color_t *out);

/* Pushes this frame so far (for the cost model, tests/bench.c). */
uint32_t present_pushes(void);
void present_frame(void);

#endif
