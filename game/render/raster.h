/* Software 3D rasterizer for the FB_W x FB_H RGB565 screen, drawn in bands.
 *
 * Per frame:
 *   r_begin(&camera);              starts an empty triangle list
 *   r_draw(&mesh, &model);         any number of times: transform, cull,
 *                                  clip and project now, queue the triangles
 *   r_render(band_h, emit, ctx);   rasterise band by band, top to bottom;
 *                                  emit() gets each finished band
 *   r_stats()                      triangles drawn this frame
 *
 * There is no full-screen framebuffer or z-buffer: each band of band_h rows
 * is cleared to the sky colour, filled into a band-sized colour buffer and
 * z-buffer, and handed to emit() (which overlays and pushes it) before the
 * next band reuses the buffers. The image does not depend on band_h.
 *
 * Pipeline for each instance: bounding-sphere cull -> per-triangle back-face
 * cull (in model space) -> model -> world -> clip -> clip against the near
 * plane, the far plane (= fog end) and a guard band at the sides -> snap to
 * 1/16 pixel -> queue. Queued triangles are bucketed by the first band they
 * touch (a stable counting sort) and drawn in submission order within each
 * band, filled with the top-left rule into the 16-bit z-buffer.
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
#include "surface.h"

/* Largest mesh (vertex count) r_draw accepts; bigger meshes are skipped. */
#define R_MAX_VERTS 64

/* Screen triangles queued per frame (after clipping and fanning); more are
 * dropped and counted in r_stats()->tris_dropped. 28 B each + 8 B of row
 * bounds, sort and band lists: 36 B a slot, ~50 KB for 1408. The city's
 * fly-through peaks at ~990 (mega area), the challenge riders (tests) at
 * ~960;
 * make bench fails above R_TRIS_HEADROOM of the cap, to keep room for
 * views the fly path misses. */
#ifndef R_MAX_TRIS
#define R_MAX_TRIS 1408
#endif
#define R_TRIS_HEADROOM 0.75f

/* Tallest band r_render accepts; sizes the band colour and z buffers
 * (FB_W * 4 B per row). */
#ifndef R_BAND_H_MAX
#define R_BAND_H_MAX 15
#endif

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
  uint32_t tris_queued; /* screen triangles queued (fans of clipped ones) */
  uint32_t tris_dropped; /* screen triangles lost: queue full */
  uint32_t pixels_covered; /* pixel centres inside, before the depth test;
                              complete once r_render returns */
  /* Work done, for the frame-time cost model (tests/bench.c): */
  uint32_t verts;      /* vertices transformed */
  uint32_t tris_tested; /* triangles back-face tested */
  uint32_t meshes;     /* meshes past the bounding-sphere test */
  uint32_t fills;      /* triangle x band setups in the fill stage */
  uint32_t px_scanned; /* pixels stepped over in the fill loops */
  uint32_t px_written; /* pixels that passed the depth test */
} r_stats_t;

/* Receives each finished band. It may draw over band->px (overlays) and must
 * be done with it on return: the next band reuses the buffer. */
typedef void (*r_emit_fn)(const surface_t *band, void *ctx);

void r_begin(const r_camera_t *cam);
void r_draw(const mesh_t *mesh, const mat4_t *model);
/* False if a world-space sphere is certainly outside the view (sides,
 * near plane, or beyond fog_end): for culling whole groups of meshes. */
bool r_sphere_visible(vec3_t center, float radius);
/* band_h is clamped to 1 .. R_BAND_H_MAX; the last band may be shorter. */
void r_render(int band_h, r_emit_fn emit, void *ctx);
const r_stats_t *r_stats(void);
/* World point -> screen pixel (sx, sy) and its inverse depth, with the
 * camera of the last r_begin. False if behind the near plane or past
 * fog_end. */
bool r_project(vec3_t p, float *sx, float *sy, float *iw);
/* Inside an r_emit_fn: true if what's drawn at (x, y) of this band is
 * nearer than inverse depth iw (from r_project). False off the band. */
bool r_band_hidden(const surface_t *band, int x, int y, float iw);

/* Test hook: queue one screen-space triangle (pixel coordinates, inverse
 * depth iw > 0, larger = nearer) with a solid colour, no fog. Used by unit
 * tests to check the fill rule. Call between r_begin and r_render. */
void r_fill_test_triangle(const float xy[3][2], const float iw[3],
                          color_t color);

#endif
