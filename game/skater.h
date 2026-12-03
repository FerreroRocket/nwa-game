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
 * turning the board never touches the velocity.
 *
 * Grinding, the board is locked onto a park segment (park.h) and only
 * moves along it. Grinds and manuals have a balance meter; when it fails,
 * or on a bad landing or a head-on wall hit, the skater bails: the rider
 * tumbles, the board flies off, and after BAIL_TIME it respawns at the
 * last safe spot. Tuning: tuning.h. */
#ifndef GAME_SKATER_H
#define GAME_SKATER_H

#include <stdbool.h>
#include <stdint.h>

#include "render/math3d.h"

typedef struct {
  bool push;  /* push (held: keeps pushing, one cycle after another) */
  bool left;  /* carve left (air: spin) */
  bool right; /* carve right */
  bool brake; /* brake / powerslide */
  float pop;  /* grounded: pop off the surface at this speed (m/s); 0 = no */
  bool board_free; /* the board isn't under the feet (a flip or spin still
                      turning it, or grabbed): landing now is a bail */
  int manual;      /* wanted: +1 manual, -1 nose manual, 0 none (grounded:
                      starts/ends one; airborne: landing starts one) */
  bool air_out;    /* UP held, not grabbing: off a vertical lip (at takeoff
                      or just after), air out onto the deck (tuning.h) */
  int flip;        /* airborne, held: body flip about the axle axis, +1
                      nose up first, -1 nose down first; starts one, and
                      while held keeps adding turns (double, triple ...) */
  float air_score; /* points of the tricks in this air so far (auto-pump) */
  bool air_trick;  /* this air has a trick other than an ollie or nollie
                      (the rider's land_chance applies to its landing) */
} skater_input_t;

/* How the last landing went (tuning.h, "Landing quality"). BAD = bailed. */
typedef enum { LAND_CLEAN, LAND_SKETCHY, LAND_BAD } land_quality_t;

/* Why the last bail happened. */
typedef enum {
  BAIL_NONE,
  BAIL_TILT,    /* landed with the board tilted too far */
  BAIL_YAW,     /* landed too far off the direction of travel */
  BAIL_LOOSE,   /* landed (or locked on) with the board not caught */
  BAIL_BALANCE, /* the balance meter ran out */
  BAIL_WALL,    /* hit a wall head-on */
  BAIL_FLIP,    /* landed with a body flip well short */
  BAIL_LUCK,    /* a trick landing the rider's land_chance didn't make */
} bail_reason_t;

/* Balance meter for grinds and manuals (tuning.h, "Balance meter"). */
typedef struct {
  float x, v;      /* -1 (left) .. +1 (right): fails at either end */
  float t;         /* s on */
  float wobble;    /* current random push, -1..1 */
  float wobble_t;  /* s until the next one */
} balance_t;

typedef struct {
  vec3_t pos;   /* contact point: bottom centre of the board */
  vec3_t vel;   /* m/s */
  vec3_t up;    /* board up; the surface normal while grounded */
  vec3_t fwd;   /* board nose direction, unit, perpendicular to up */
  bool grounded;
  int surface;  /* SURF_* ridden (grounded), or last left (airborne) */

  float push_t;        /* s into the current push cycle, -1: none */
  bool fakie;          /* rolling tail first */
  float slide_dir;     /* +1 left / -1 right: DOWN alone pivots this way */
  float slip;          /* sideways speed across the wheels, m/s */
  float lean;          /* -1..1, eased carve input (visual) */
  float air_time;      /* s airborne so far (0 when grounded) */
  float catch_age;     /* s since the board was last loose; capped */
  bool flow;           /* this air took off from a slope (tuning.h) */
  int lip_id;          /* this air left a vertical lip (its surface id;
                          0: no): park_lip_guide keeps it over the
                          transition */
  bool pumping;        /* just auto-pumped a landing (visual: crouch) */
  float pump_vis_t;    /* s left of that crouch */
  bool aired_out;      /* this air off a lip has the re-entry helper off */
  bool reentry;        /* the last air off a vertical lip came back in
                          (readout: RE ON) */
  float air_spin;      /* rad turned about the board's up in this air
                          (+ = left) */
  float body_flip;     /* rad of body flip in this air (+ = nose up);
                          the drawn rider and board turn by it about the
                          axle axis, up/fwd stay the unflipped frame */
  float body_flip_to;  /* where the flip in progress stops (a multiple of
                          2 pi); equal to body_flip when none is */
  int flip_dir;        /* this air's flip: +1 / -1 (0: none yet) */
  int flip_turns;      /* ... turns of it so far (started ones) */
  uint32_t flip_seq;   /* counts flips started the other way or afresh
                          (a new trick), for tricks.c */
  /* Auto-pump (tuning.h): reference energy per kg (v^2/2 + g y) from the
   * last re-entry landing or drop-in, its age (s; < 0: none), and the
   * speed the last re-entry landing gained (m/s, may be < 0). */
  float pump_ref_e, pump_ref_t, pump_gain;
  bool lip_popped;     /* ollied at the lip on this climb already */

  /* Grinding: locked onto k_park_segs[grind] (park.h), else -1. While
   * grinding, `grounded` is false (skater_on_surface() is true). */
  int grind;
  bool grind_perp;     /* board across the segment: a slide */
  float grind_side;    /* +1/-1: which side of it the board came from */
  int relock_seg;      /* segment that can't be locked onto again yet */
  float relock_t;      /* ... for this long (s) */
  int manual;          /* grounded: +1 manual, -1 nose manual, 0 none */
  balance_t bal;       /* grinding or manualling */
  uint32_t rng;        /* balance wobble and bail scatter (seeded) */
  /* The rider (character.h): skater_reset makes both 1, respawns keep
   * them (skater_set_rider sets them):
   * chance (0..1) that a trick landing (or lock-on) that would be clean
   * or sketchy stands, else a bail (1: always; ollies and pushing never
   * roll); and how wild the bail is (1: normal; the board thrown higher,
   * the rider hopping and rolling faster). skater_set_rider. */
  float land_chance, bail_drama;

  /* Bail: bail_t >= 0 (s) while tumbling; pos/vel are then the rider's,
   * sliding on whatever it lies on. */
  float bail_t;
  bail_reason_t bail_reason;
  vec3_t bail_axis;    /* the rider rolls over about this (horizontal) */
  float tumble;        /* rad rolled */
  vec3_t board_pos, board_vel;  /* the loose board: centre, m/s */
  vec3_t board_fwd, board_up;   /* its nose and up */
  vec3_t board_spin;            /* angular velocity, rad/s (axis * rate) */

  /* Respawn: safe spots sampled every SAFE_SPOT_EVERY while rolling on
   * flat ground ([0] newest); respawn uses [1]. */
  vec3_t safe_pos[2], safe_dir[2];
  int safe_surface[2];
  float safe_t;

  /* For tests and the readout. */
  uint32_t landings, bails, wall_hits, pops, pushes, grinds, respawns;
  uint32_t pumps, airs_out;
  land_quality_t land_quality; /* of the last landing */
  float land_tilt;             /* rad between board up and the surface */
  float land_catch_age;        /* catch_age when it landed */
  float takeoff_speed; /* speed at the last takeoff */
  float takeoff_y;     /* height of the last takeoff */
  float land_speed_in, land_speed_out; /* speed just before/after landing */
} skater_t;

/* Standing still on the ground at (x, 0, z), nose toward yaw (0 = -z,
 * positive turns left). */
void skater_reset(skater_t *sk, float x, float z, float yaw);
/* The rider's stats (see skater_t.land_chance); call after
 * skater_reset (respawns keep them). */
void skater_set_rider(skater_t *sk, float land_chance, float bail_drama);
/* One physics tick of TICK_DT. */
void skater_step(skater_t *sk, skater_input_t in);
float skater_speed(const skater_t *sk);
/* Standing still at the last safe spot (also the quick reset). */
void skater_respawn(skater_t *sk);
/* On the ground or grinding (not airborne, not bailing). */
bool skater_on_surface(const skater_t *sk);
bool skater_bailing(const skater_t *sk);

#endif
