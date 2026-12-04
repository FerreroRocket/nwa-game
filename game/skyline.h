/* The skyline: the distant scene behind everything, from the level's
 * panoramas (level.h lvl_skyline_t), worked out per screen column each
 * frame and handed to the rasteriser (raster.h r_set_skyline). */
#ifndef GAME_SKYLINE_H
#define GAME_SKYLINE_H

#include <stdbool.h>

#include "level.h"
#include "render/raster.h"

/* After r_begin(cam): the skyline for this camera (night: the night's
 * colours), set on the rasteriser. Nothing if the level has none. */
void skyline_frame(const level_t *lv, const r_camera_t *cam, bool night);

/* Columns x panoramas worked out this frame (the bench's cost model). */
int skyline_work(void);

#endif
