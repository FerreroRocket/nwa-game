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
  bool pump;        /* PUMP_KEY held, not grabbing: pumps on a curved
                      wall (tuning.h "Pumping", "Air pump") */
  bool pump_no_fade; /* PUMP FADE: OFF: the pump's gain never fades */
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
  BAIL_LUCK,    /* a landing or lock-on the rider's chance didn't make */
  BAIL_OLLIE,   /* an ollie popped too hard for the rider (rider_t) */
  BAIL_SHAKY,   /* a transition the rider's trans_bail roll failed */
  BAIL_FALL,    /* a random fall while rolling (QUIRK_EV_FALL) */
  BAIL_ASLEEP,  /* asleep: rolled into something or to a stop */
  BAIL_PUSH,    /* fell pushing off (rider_t.push_bail) */
  BAIL_CRASHOUT, /* QUIRK_EV_CRASHOUT: stopped, threw the board */
} bail_reason_t;

/* A rider's random event (rider_t.event; tuning.h "Quirks"). */
typedef enum {
  QUIRK_EV_NONE,
  QUIRK_EV_CRASHOUT, /* every event_every s of riding, event_chance of a
                        crashout: stops, throws the board, respawns */
  QUIRK_EV_SLEEP,    /* ... of falling asleep: no control, rolls on */
  QUIRK_EV_FALL,     /* rolling: a fall, event_every s apart on average
                        (counted from a respawn) */
} quirk_event_t;

/* A rider's stats (character.h; QUIRKS OFF: k_rider_neutral for all).
 * Chances are 0..1 that something that would stand does: 1 never rolls
 * the random state. Scales are x the tuning.h value (1: as tuned). */
typedef struct {
  float land_chance;  /* a landing with a trick (not an ollie) in the air */
  float ollie_chance; /* a landing of an air that popped with no trick but
                         the ollie (or nollie) */
  float grind_chance; /* a lock-on onto a grind */
  float trans_bail;   /* bail chance per transition event: riding up a
                         ramp's wall, a re-entry landing, a drop-in */
  float ollie_max_pop; /* > 0: an ollie popped faster (m/s) always bails
                          on landing */
  float push_bail;    /* bail chance as the first push after a (re)spawn
                         kicks off */
  int prove_tricks;   /* > 0: once the first push and this many tricks
                         (landings that roll, lock-ons) after a (re)spawn
                         stand, AURA: the rider rides neutral until the
                         next bail */
  float pop_height;   /* x pop height (the pop speed x its square root) */
  float push_speed;   /* x PUSH_MAX_SPEED */
  float pump_speed;   /* x PUMP_TOP_SPEED */
  float carve;        /* x CARVE_RATE, CARVE_RATE_FAST */
  float spin;         /* x AIR_SPIN_RATE */
  float land_limit;   /* x LAND_MAX_TILT, LAND_MAX_YAW (bail limits) */
  float bail_drama;   /* 1: a normal bail; more: the board thrown higher,
                         the rider hopping and rolling faster */
  float bail_slide;   /* bails slide this many times as far (friction
                         divided by it) */
  int event;          /* quirk_event_t */
  float event_every;  /* s (see quirk_event_t) */
  float event_chance; /* per roll (CRASHOUT, SLEEP) */
} rider_t;

extern const rider_t k_rider_neutral;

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
  /* Pumping (tuning.h). The key: s held (< 0: not held); this
   * hold pumped down a wall (no manual from it, no flick unless fresh);
   * it was pressed late in a lip air (no flick from it). */
  float pump_hold_t;
  bool pump_run, pump_late;
  /* The pass: 0 none, 1 going down, 2 at the bottom, key still held;
   * s since its top (1) or bottom (2); press quality (< 0: not pressed
   * yet); energy per kg it added; s since 8 was let go in it (< 0: not). */
  int pass;
  float pass_t, pass_qp, pass_gain, pass_rel_t;
  float pump_q;        /* the last well-timed pump's quality (popup) */
  float pump_popup_t;  /* s left showing it */
  float pump_extend_t; /* s left of the legs-extended pose */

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
  /* The rider (character.h): skater_reset makes it k_rider_neutral,
   * respawns keep it (skater_set_rider sets it). */
  rider_t rider;       /* in effect (neutral once proven: prove_tricks) */
  rider_t base;        /* the character's, back at each respawn */
  bool push_proven;    /* the first push since the (re)spawn stood */
  int tricks_proven;   /* ... and this many tricks */
  /* Quirks (rider_t.event, tuning.h "Quirks"). Respawns keep ride_t. */
  float ride_t;        /* s of riding towards the next event roll */
  float spawn_t;       /* s since the last reset or respawn */
  bool event_due;      /* a roll came up: the event starts when it can */
  float sleep_t;       /* > 0: asleep, s left */
  float aura_t;        /* > 0: AURA showing (proven), s left */
  bool push_was;       /* in.push last tick (pressing OK wakes) */
  bool climbing;       /* riding up a transition (trans_bail rolled) */
  float air_pop;       /* this air's pop speed (m/s; 0: not popped) */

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
  uint32_t carve_pumps, air_pumps; /* passes pumped (scored), air
                                      pumps (landings it added to) */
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
/* The rider's stats (rider_t); call after skater_reset (respawns keep
 * them). Ends any quirk event under way (asleep, one due). */
void skater_set_rider(skater_t *sk, const rider_t *r);
/* One physics tick of TICK_DT. */
void skater_step(skater_t *sk, skater_input_t in);
float skater_speed(const skater_t *sk);
/* Standing still at the last safe spot (also the quick reset). */
void skater_respawn(skater_t *sk);
/* On the ground or grinding (not airborne, not bailing). */
bool skater_on_surface(const skater_t *sk);
bool skater_bailing(const skater_t *sk);
/* Asleep (QUIRK_EV_SLEEP): no control. */
bool skater_asleep(const skater_t *sk);
/* AURA showing: the rider just proved himself (rider_t.prove_tricks). */
bool skater_aura(const skater_t *sk);
/* Riding a curved wall (quarter pipe, half pipe or bowl: pumps). */
bool skater_on_wall(const skater_t *sk);

#endif
