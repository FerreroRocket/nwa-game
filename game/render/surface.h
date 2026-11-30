/* A horizontal band of the FB_W x FB_H screen: rows y0 .. y0 + h - 1, FB_W
 * pixels each, row-major, stride FB_W. The renderer hands these out one at a
 * time, top to bottom; a full framebuffer is the band {fb, 0, FB_H}. */
#ifndef RENDER_SURFACE_H
#define RENDER_SURFACE_H

#include "../../platform/platform.h"

typedef struct {
  color_t *px; /* px[(y - y0) * FB_W + x] is screen pixel (x, y) */
  int y0;
  int h;
} surface_t;

#endif
