/* The skatepark's layout and its collision geometry.
 *
 * The colliders are exact shapes (the ramp is a true circular arc; its mesh
 * is 6 flat segments, at most 2 cm off) and must match where game.c places
 * the meshes from tools/gen-meshes.py; tests check they agree.
 *
 * Rideable surfaces have a normal and a signed distance: how far a point is
 * above the surface along its normal (negative = below / inside). Solids
 * (the ramp block, the ledge, the rail) also block from the sides. */
#ifndef GAME_PARK_H
#define GAME_PARK_H

#include <stdbool.h>
#include <stdint.h>

#include "render/math3d.h"

/* Quarter pipe facing +z: a circular transition of radius QP_R from its foot
 * (z = QP_Z, y = 0) up to vertical at the coping (z = QP_Z - QP_R,
 * y = QP_R), then a flat deck QP_DECK deep, |x| <= QP_HALF_W. */
#define PARK_QP_Z (-6.0f)
#define PARK_QP_R 2.0f
#define PARK_QP_DECK 1.2f
#define PARK_QP_HALF_W 3.0f
/* Box ledge (mesh_ledge: 1.2 x 0.5 x 5 m) and flat rail (mesh_rail:
 * 0.2 x 0.7 x 6 m, solid down to the ground for collision), centred here. */
#define PARK_LEDGE_X (-4.5f)
#define PARK_LEDGE_Z 1.0f
#define PARK_RAIL_X 4.5f
#define PARK_RAIL_Z 1.0f
/* The park ends at |x|, |z| = PARK_HALF (the ground mesh goes on further). */
#define PARK_HALF 30.0f

enum {
  SURF_NONE = -1,
  SURF_GROUND,
  SURF_RAMP, /* the quarter pipe's curved transition */
  SURF_DECK, /* its flat top */
  SURF_LEDGE,
  SURF_RAIL,
  SURF_COUNT
};

typedef struct {
  int id;
  vec3_t point;  /* closest point on the surface */
  vec3_t normal; /* unit, pointing out of the surface */
  float dist;    /* signed distance of the query point above the surface */
} park_hit_t;

/* Grind segments: straight edges the board can lock onto (skater.c), as
 * static const data matching the meshes: the rail's top, the ledge's four
 * top edges, and the quarter pipe's coping. The board grinds along the
 * segment itself (on a ledge, right on its edge). */
enum {
  PARK_SEG_LIP = 1, /* the coping: for lip tricks (not locked onto yet) */
};
typedef struct {
  vec3_t a, b;
  uint8_t flags;
} park_seg_t;
#define PARK_SEGS 6
extern const park_seg_t k_park_segs[PARK_SEGS];

/* Surface id at point p: false if p isn't over that surface (outside its
 * extent). */
bool park_surface(int id, vec3_t p, park_hit_t *hit);

/* Pushes p out of the solids' sides and keeps it inside the park, for a
 * circle of the given radius in the ground plane. Velocity into a wall is
 * reflected, scaled by `bounce`. Returns true if anything was hit. */
bool park_walls(vec3_t *p, vec3_t *v, float radius, float bounce);

/* After leaving surface id while moving up past its edge: for the ramp's
 * coping, moves p just in front of the coping and removes the velocity
 * toward the deck, so the rider falls back into the transition. */
void park_lip_assist(int id, vec3_t *p, vec3_t *v);

/* True if p is within `margin` of any geometry (ground included). */
bool park_solid(vec3_t p, float margin);

#endif
