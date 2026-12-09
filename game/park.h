/* Collision geometry of the current level (level.h): rideable surfaces,
 * walls, solidity for the camera, grind segments.
 *
 * The colliders are exact shapes (a quarter pipe is a true circular arc;
 * its mesh is flat segments, at most a few cm off). Every query looks only
 * at the colliders the level's grid lists for the cell the point is in, so
 * its cost depends on how busy that spot is, not on the size of the level.
 *
 * Rideable surfaces have a normal and a signed distance: how far a point is
 * above the surface along its normal (negative = below / inside). Solids
 * also block from the sides (walls). */
#ifndef GAME_PARK_H
#define GAME_PARK_H

#include <stdbool.h>
#include <stdint.h>

#include "level.h"
#include "render/math3d.h"

/* The lab level (levels/lab.lvl, the test park), for tests: a quarter pipe
 * facing +z: a circular transition of radius QP_R from its foot
 * (z = QP_Z, y = 0) up to vertical at the coping (z = QP_Z - QP_R,
 * y = QP_R), then a flat deck QP_DECK deep, |x| <= QP_HALF_W. A box ledge
 * (1.2 x 0.5 x 5 m) and a flat rail (0.2 x 0.7 x 6 m, solid down to the
 * ground), centred at the given points. The park ends at |x|, |z| =
 * PARK_HALF. */
#define PARK_QP_Z (-6.0f)
#define PARK_QP_R 2.0f
#define PARK_QP_DECK 1.2f
#define PARK_QP_HALF_W 3.0f
#define PARK_LEDGE_X (-4.5f)
#define PARK_LEDGE_Z 1.0f
#define PARK_RAIL_X 4.5f
#define PARK_RAIL_Z 1.0f
#define PARK_HALF 30.0f

/* Surface ids: 0 is the ground (y = 0, everywhere but the level's holes);
 * collider c's parts are
 * park_surface_id(c, part). */
#define SURF_NONE (-1)
#define SURF_GROUND 0
enum {
  PART_TOP = 0, /* box/slope top; quarter pipe or corner transition */
  PART_DECK = 1, /* quarter pipe deck */
  PART_VERT = 2, /* quarter pipe or corner vert above the transition */
  PARTS = 3
};
static inline int park_surface_id(int col, int part) {
  return 1 + col * PARTS + part;
}

/* What kind of surface an id is. */
typedef enum {
  SURFK_NONE,
  SURFK_GROUND,
  SURFK_FLAT,  /* box top, deck */
  SURFK_SLOPE,
  SURFK_TRANS, /* quarter pipe / bowl transition */
  SURFK_VERT,
  SURFK_PIPE,  /* inside a pipe: its wall or its floor */
  SURFK_LOOP,
} surf_kind_t;
surf_kind_t park_surface_kind(int id);
/* Transition radius of a quarter pipe or bowl surface (its transition or
 * vert), 0 for anything else. */
float park_surface_radius(int id);
/* A curved wall's coping height (world y, at p's place along a sloped
 * quarter pipe) and its height above its foot, for a quarter pipe or bowl
 * surface (its transition or vert). False for anything else. */
bool park_surface_coping(int id, vec3_t p, float *y, float *h);
/* A curved wall to pump on (tuning.h "Pumping"): a quarter pipe's or
 * bowl's transition or vert that rises to (nearly) vertical, height at
 * least PARK_WALL_MIN_H x its radius. Kickers and launch ramps are
 * not. */
#define PARK_WALL_MIN_H 0.9f
bool park_pump_wall(int id);

typedef struct {
  int id;
  vec3_t point;  /* closest point on the surface */
  vec3_t normal; /* unit, pointing out of the surface */
  float dist;    /* signed distance of the query point above the surface */
} park_hit_t;

/* Selects the level all queries use (tests and replays: the lab). */
void park_set_level(const level_t *lv);
const level_t *park_level(void);

/* Surface id at point p: false if p isn't over that surface (outside its
 * extent). */
bool park_surface(int id, vec3_t p, park_hit_t *hit);

/* Every surface whose extent covers p: the ground first, then the nearby
 * colliders' parts in index order. Returns how many (at most max). */
int park_surfaces(vec3_t p, park_hit_t *hits, int max);
#define PARK_MAX_HITS 24

/* True if p is over a hole in the ground (a pit: level.h). */
bool park_in_hole(vec3_t p);
/* p is underground: below the ground (PARK_UNDER_Y) and not in a hole (a
 * pit): in a tunnel, or in solid earth. */
#define PARK_UNDER_Y (-0.25f)
bool park_underground(vec3_t p);

/* Pushes p out of the solids' sides and keeps it inside the level, for a
 * circle of the given radius in the ground plane. Velocity into a wall is
 * reflected, scaled by `bounce`. Returns true if anything was hit. */
bool park_walls(vec3_t *p, vec3_t *v, float radius, float bounce);

/* After leaving surface id while moving up past its edge: for a vertical
 * coping, moves p just in front of the coping and removes the velocity
 * toward the deck, so the rider falls back into the transition. */
bool park_lip_assist(int id, vec3_t *p, vec3_t *v); /* true if it did */

/* Guiding an air off a vertical lip (lip_id: the surface it left, for
 * its coping height). While p is up at the coping, on whichever quarter
 * pipe or bowl corner (with that coping height) it's over: p is kept just
 * in front of the coping and the velocity toward the deck removed; on a
 * corner, the horizontal velocity first turns with the curve, by *yaw
 * (rad about +y), which the caller applies to the board too. */
void park_lip_guide(int lip_id, vec3_t *p, vec3_t *v, vec3_t prev,
                    float *yaw);

/* Rolling off the deck (surface from_id) of a quarter pipe or bowl corner
 * with a vertical top, over its coping: the transition just below the
 * coping where p is (for a drop-in). Off a strip (a sweep's ramp) onto
 * a piece of it ahead steeper than STRIP_DROP_IN_G (a roll-in): its top
 * under p. False if from_id isn't such a deck or p isn't past its
 * coping. */
bool park_drop_in(int from_id, vec3_t p, park_hit_t *hit);

/* True if p is within `margin` of any geometry (ground included). */
bool park_solid(vec3_t p, float margin);

/* Grind segments: straight edges the board can lock onto (skater.c). */
typedef struct {
  vec3_t a, b;
  uint8_t flags; /* SEG_* (level.h) */
} park_seg_t;
int park_seg_count(void);
park_seg_t park_seg(int i);
/* Segments listed near p (ascending index); returns the count. */
int park_segs_near(vec3_t p, const uint16_t **idx);

/* Surfaces ridden any way up (pipes, loops, lofted quarter pipes): on
 * these the board stays on while the curve holds it (skater.c: v^2 x the
 * bend >= the part of gravity pulling it off), whichever way up it is,
 * and the camera rolls with it. */
bool park_surface_free(int id);
/* True if surface ids a and b are parts of the same collider. */
bool park_same_collider(int a, int b);
/* How sharply the surface curves toward the rider at p, moving along
 * unit dir (1/m: the normal curvature; 0 flat or for anything but a
 * pipe's wall, a loop or a quarter pipe's transition). */
float park_surface_bend(int id, vec3_t p, vec3_t dir);
/* On a loop: its axis (toward the exit lane), the way round at p
 * (forward), the band's drift along the axis per metre round (pitch)
 * and how far p is along the axis from the band's middle. False if id
 * isn't a loop. */
bool park_loop_lane(int id, vec3_t p, vec3_t *axis, vec3_t *around,
                    float *pitch, float *off);

/* In a pipe (surface id its wall or floor): the point on its axis level
 * with p (held within its length) and the axis's unit direction (a to b).
 * False if id isn't a pipe's. */
/* On a bent tube (a sweep): its path's turn per metre at p (+ left,
 * about +y) and its heading there; false elsewhere. The board turns with
 * it as it goes along (skater.c), as a rider carves round a bend. */
bool park_tube_turn(int id, vec3_t p, float *k, vec3_t *t);
bool park_pipe_axis(int id, vec3_t p, vec3_t *on_axis, vec3_t *dir);

/* Collider evaluations so far (for the frame-time cost model). */
extern uint32_t park_stat_tests;

#endif
