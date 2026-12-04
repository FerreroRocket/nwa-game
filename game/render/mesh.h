/* Static triangle meshes. Define them as `static const` (or plain `const`) so
 * they live in flash, not RAM.
 *
 * Winding: counter-clockwise when seen from the front (outside). Faces seen
 * from behind are culled. Each triangle carries its own flat base colour;
 * a mesh may also give each triangle's corners their own base colours
 * (vcol), which the rasteriser interpolates across the triangle (Gouraud).
 * tris[].color is then their average. A prelit mesh's colours already
 * include the lighting.
 *
 * A mesh may also texture its triangles (tmat, uv): near the camera a
 * textured triangle is drawn with its texture (r_set_surface_textures) at
 * a shade level, beyond r_camera_t.tex_far in its flat colour (which is
 * then the texture's average at that shade). */
#ifndef RENDER_MESH_H
#define RENDER_MESH_H

#include <stddef.h>
#include <stdint.h>

#include "../../platform/platform.h"
#include "math3d.h"

#define MESH_SHADE 2 /* mesh_t.prelit: a shadow overlay */

typedef struct {
  uint16_t v[3];
  color_t color; /* unlit base colour, RGB565 */
} mesh_tri_t;

typedef struct {
  const vec3_t *verts;
  const mesh_tri_t *tris;
  uint16_t n_verts; /* at most R_MAX_VERTS */
  uint16_t n_tris;
  /* Bounding sphere in model space, used to skip off-screen instances. */
  vec3_t center;
  float radius;
  /* Per-corner base colours, 3 per triangle in tris[].v order; NULL: each
   * triangle is flat (tris[].color). */
  const color_t *vcol;
  /* Nonzero: the colours (tris[].color, vcol) are already lit (baked for
   * the camera's light: level meshes, which never move or turn), so
   * r_draw uses them as they are. MESH_SHADE: a shadow overlay, lying on
   * surfaces drawn before it: each triangle's colour is a factor per
   * channel (channel / its maximum) that multiplies what's drawn under
   * it (r_draw: no depth write, never textured). */
  uint8_t prelit;
  /* Textures: 2 bytes per triangle, the texture's index
   * (R_TEX_NONE: flat) and its shade level (0 .. R_TEX_SHADES - 1); and 6
   * texture coordinates per triangle (u, v at each corner, in 1/8
   * texel, R_MESH_UV_ONE). NULL: none. */
  const uint8_t *tmat;
  const int16_t *uv;
} mesh_t;

/* A prelit mesh's second lighting set (the night: tools/gen-level.py
 * night_mesh), parallel to its own: each triangle's colour, its corners'
 * (NULL: flat) and its texture's shade level (NULL: none textured).
 * Handed to the rasteriser per draw (r_draw_night). */
typedef struct {
  const color_t *col;
  const color_t *vcol;
  const uint8_t *shade;
} mesh_night_t;

#endif
