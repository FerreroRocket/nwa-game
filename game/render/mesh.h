/* Static triangle meshes. Define them as `static const` (or plain `const`) so
 * they live in flash, not RAM.
 *
 * Winding: counter-clockwise when seen from the front (outside). Faces seen
 * from behind are culled. Each triangle carries its own flat base colour. */
#ifndef RENDER_MESH_H
#define RENDER_MESH_H

#include <stdint.h>

#include "../../platform/platform.h"
#include "math3d.h"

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
} mesh_t;

#endif
