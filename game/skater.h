/* The skater: a board with a rider, simulated at a fixed TICK_HZ.
 *
 * Grounded, the board sits on a park surface (park.h): `up` is the surface
 * normal, velocity is tangent to it, and each tick it re-snaps to the
 * surface, turning the velocity with it (speed kept), which is how it rides
 * up and down the ramp's transition. When no surface is in reach (off the
 * coping, off a ledge) it goes airborne and falls under gravity; landing
 * keeps the velocity along the surface if the board is aligned with it.
 *
 * Velocity and heading are independent: turning the board only changes
 * which part of the velocity rolls (along the wheels, either way) and which
 * part slides (across them, scrubbed off by limited grip). In the air,
 * turning the board never touches the velocity. Tuning: tuning.h. */
#ifndef GAME_SKATER_H
#define GAME_SKATER_H

#include <stdbool.h>
#include <stdint.h>

#include "render/math3d.h"

typedef struct {
  bool push;  /* kick (held: keeps kicking, with a cooldown) */
  bool left;  /* carve left (air: spin) */
  bool right; /* carve right */
  bool brake; /* brake / powerslide */
} skater_input_t;

typedef struct {
  vec3_t pos;   /* contact point: bottom centre of the board */
  vec3_t vel;   /* m/s */
  vec3_t up;    /* board up; the surface normal while grounded */
  vec3_t fwd;   /* board nose direction, unit, perpendicular to up */
  bool grounded;
  int surface;  /* SURF_* ridden (grounded), or last left (airborne) */

  float push_left;     /* s left in the current kick (0: not kicking) */
  float push_cooldown; /* s before the next kick may start */
  bool fakie;          /* rolling tail first */
  float slide_dir;     /* +1 left / -1 right: DOWN alone pivots this way */
  float slip;          /* sideways speed across the wheels, m/s */
  float lean;          /* -1..1, eased carve input (visual) */
  float air_time;      /* s airborne so far (0 when grounded) */

  /* For tests and the readout. */
  uint32_t landings, bails, wall_hits;
  float takeoff_speed; /* speed at the last takeoff */
  float land_speed_in, land_speed_out; /* speed just before/after landing */
} skater_t;

/* Standing still on the ground at (x, 0, z), nose toward yaw (0 = -z,
 * positive turns left). */
void skater_reset(skater_t *sk, float x, float z, float yaw);
/* One physics tick of TICK_DT. */
void skater_step(skater_t *sk, skater_input_t in);
float skater_speed(const skater_t *sk);

#endif
