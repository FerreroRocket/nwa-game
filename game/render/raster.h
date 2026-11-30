/* Software 3D rasterizer for the FB_W x FB_H RGB565 framebuffer.
 *
 * Per frame:
 *   r_begin(fb, &camera);      clears to the sky colour, clears the z-buffer
 *   r_draw(&mesh, &model);     any number of times
 *   r_stats()                  triangles drawn this frame
 *
 * Pipeline for each instance: bounding-sphere cull -> per-triangle back-face
 * cull (in model space) -> model -> world -> clip -> clip against the near
 * plane, the far plane (= fog end) and a guard band at the sides -> snap to
 * 1/16 pixel -> fill with the top-left rule into the 16-bit z-buffer.
 *
 * Shading is flat: base colour * (ambient + diffuse * max(0, n.L)) with one
 * directional light, then per-pixel depth fog that blends into the sky colour.
 *
 * Model matrices must be rigid (rotation + translation, no scale): culling
 * and lighting use the transpose of the rotation as its inverse. */
#ifndef RENDER_RASTER_H
#define RENDER_RASTER_H

#include <stdint.h>

#include "../../platform/platform.h"
#include "math3d.h"
#include "mesh.h"

/* Largest mesh (vertex count) r_draw accepts; bigger meshes are skipped. */
#define R_MAX_VERTS 64

typedef struct {
  vec3_t eye;
  vec3_t target;
  float fovy_deg;
  float near;
  float fog_start; /* fog starts at this view depth ... */
  float fog_end;   /* ... and is solid sky here; also the far plane */
  vec3_t light_dir; /* direction the light travels (need not be unit) */
  float ambient;    /* 0..1 */
  color_t sky;
} r_camera_t;

typedef struct {
  uint32_t tris_drawn;  /* source triangles that reached the fill stage */
  uint32_t pixels_covered; /* pixel centres inside, before the depth test */
} r_stats_t;

void r_begin(color_t fb[FB_H][FB_W], const r_camera_t *cam);
void r_draw(const mesh_t *mesh, const mat4_t *model);
const r_stats_t *r_stats(void);

/* RAM taken by the z-buffer (the framebuffer is the backend's: same size). */
#define R_ZBUFFER_BYTES ((unsigned)(FB_W * FB_H * sizeof(uint16_t)))

/* Test hook: fill one screen-space triangle (pixel coordinates, inverse depth
 * iw > 0, larger = nearer) with a solid colour, no fog. Used by unit tests to
 * check the fill rule. r_begin must have been called. */
void r_fill_test_triangle(const float xy[3][2], const float iw[3],
                          color_t color);

#endif
